"""Automatically synchronize one GL30 board with this Windows PC over USB.

The Startup shortcut runs clock-only `watch`, which releases the port after each
transaction. Opt-in audio or weather updates keep the port open during `watch`.
Use `stop` to release it for firmware debugging. USB DTR and RTS stay disabled.
"""
import argparse
from contextlib import contextmanager
import ctypes
from ctypes import wintypes
import json
import logging
from logging.handlers import RotatingFileHandler
from pathlib import Path
import re
import sys
import time

import serial
from serial.tools import list_ports


MIN_UNIX = 946684800
MAX_UNIX = 4102444800
MUTEX_NAME = r'Local\GL30UsbClock'
EVENT_NAME = r'Local\GL30UsbClockStop'
POLL_SECONDS = 5
RESYNC_SECONDS = 300
MAX_LINE_BYTES = 16 * 1024
STATUS_PREFIX = b'GL30_STATUS '
VOLUME_EVENT = re.compile(rb'GL30_VOLUME (100|[1-9][0-9]|[0-9]) ([01])')


def find_device(device_serial):
    return next((p.device for p in list_ports.comports()
                 if (p.vid, p.pid) == (0x303A, 0x1001)
                 and (p.serial_number or '').upper() == device_serial.upper()), None)


@contextmanager
def _serial_connection(port):
    connection = serial.Serial(port=None, baudrate=115200, timeout=0.1, write_timeout=1)
    connection.port = port
    connection.dtr = False
    connection.rts = False
    connection.open()
    try:
        connection.reset_input_buffer()
        yield connection
    finally:
        connection.close()


class _Console:
    def __init__(self, connection):
        self.connection = connection
        self.on_volume = None
        self._partial = bytearray()
        self._discarding = False

    def discard_input(self):
        self.connection.reset_input_buffer()
        self._partial.clear()
        self._discarding = False

    def lines(self, deadline):
        while time.monotonic() < deadline:
            end = self._partial.find(b'\n')
            if end < 0:
                self._partial.extend(self.connection.read(min(self.connection.in_waiting or 1, 4096)))
                if len(self._partial) > MAX_LINE_BYTES and b'\n' not in self._partial:
                    self._partial.clear()
                    self._discarding = True
                continue
            line = bytes(self._partial[:end]).removesuffix(b'\r')
            del self._partial[:end + 1]
            if self._discarding or end > MAX_LINE_BYTES:
                self._discarding = False
                continue
            if self.on_volume is not None:
                match = VOLUME_EVENT.fullmatch(line)
                if match:
                    self.on_volume(int(match[1]), match[2] == b'1')
                    continue
            yield line


def _read_status(console):
    console.connection.write(b'STATUS\n')
    for line in console.lines(time.monotonic() + 3):
        if not line.startswith(STATUS_PREFIX):
            continue
        state = json.loads(line[len(STATUS_PREFIX):])
        ui = state.get('ui') if isinstance(state, dict) else None
        if (not isinstance(ui, dict) or type(ui.get('clock_valid')) is not bool
                or type(ui.get('clock_unix')) is not int or type(state.get('uptime_ms')) is not int):
            raise RuntimeError('GL30 firmware has no clock status; update firmware first')
        return state
    raise RuntimeError('GL30 STATUS timeout (booting, disconnected, or other firmware)')


def _sync_clock(console, port, force):
    state = _read_status(console)
    ui = state['ui']
    epoch = int(time.time())
    if not MIN_UNIX <= epoch <= MAX_UNIX:
        raise RuntimeError('PC clock is outside the supported 2000..2100 range')
    needed = force or not ui['clock_valid'] or abs(ui['clock_unix'] - epoch) > 2
    if needed:
        console.connection.write(f'TIME {epoch}\n'.encode('ascii'))
        expected = f'clock set to {epoch}'.encode('ascii')
        if not any(expected in line for line in console.lines(time.monotonic() + 3)):
            raise RuntimeError('GL30 did not acknowledge clock synchronization')
        state = _read_status(console)
        ui = state['ui']
    error_seconds = ui['clock_unix'] - int(time.time())
    if not ui['clock_valid'] or abs(error_seconds) > 2:
        raise RuntimeError('GL30 clock readback does not match PC time')
    return {'port': port, 'synced': needed, 'clock_unix': ui['clock_unix'],
            'error_seconds': error_seconds, 'uptime_ms': state['uptime_ms']}


def _sync_volume(console, audio):
    percent, muted = audio.get_volume()
    if not 0 <= percent <= 100:
        raise ValueError('Windows returned a volume outside 0..100')
    # Drop boot-time events queued before the Windows volume becomes the initial value.
    console.discard_input()
    console.connection.write(f'VOLUME {percent} {int(muted)}\n'.encode('ascii'))
    console.on_volume = audio.set_volume


def synchronize(port, force=False, *, audio=None, weather=None):
    """Verify the clock and send any explicitly enabled initial values."""
    with _serial_connection(port) as connection:
        console = _Console(connection)
        result = _sync_clock(console, port, force or audio is not None or weather is not None)
        if audio is not None:
            _sync_volume(console, audio)
        if weather is not None:
            observation = weather.fetch()
            if observation is not None and observation.is_fresh():
                connection.write(observation.command())
        return result


def windows_api():
    api = ctypes.WinDLL('kernel32', use_last_error=True)
    api.CreateMutexW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.LPCWSTR]
    api.CreateMutexW.restype = wintypes.HANDLE
    api.CreateEventW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR]
    api.CreateEventW.restype = wintypes.HANDLE
    api.OpenEventW.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR]
    api.OpenEventW.restype = wintypes.HANDLE
    api.SetEvent.argtypes = [wintypes.HANDLE]
    api.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    api.WaitForSingleObject.restype = wintypes.DWORD
    api.CloseHandle.argtypes = [wintypes.HANDLE]
    return api


def _watch_updates(port, device_serial, audio, weather, stopped):
    with _serial_connection(port) as connection:
        console = _Console(connection)
        result = _sync_clock(console, port, force=True)
        logging.info('sync %s', json.dumps(result))
        if audio is not None:
            _sync_volume(console, audio)
        logging.info('connected %s audio=%s weather=%s', port, audio is not None, weather is not None)
        last_sync = time.monotonic()
        next_check = last_sync + POLL_SECONDS
        last_weather = None
        while not stopped():
            if weather is not None:
                observation = weather.poll()
                if observation is not None and observation != last_weather:
                    connection.write(observation.command())
                    last_weather = observation
            for _ in console.lines(time.monotonic() + 0.25):
                pass
            if time.monotonic() < next_check:
                continue
            if find_device(device_serial) != port:
                return
            result = _sync_clock(console, port, time.monotonic() - last_sync >= RESYNC_SECONDS)
            if result['synced']:
                last_sync = time.monotonic()
                logging.info('sync %s', json.dumps(result))
            next_check = time.monotonic() + POLL_SECONDS


def watch(device_serial, *, audio=None, weather=None):
    api = windows_api()
    mutex = api.CreateMutexW(None, False, MUTEX_NAME)
    if not mutex:
        raise ctypes.WinError(ctypes.get_last_error())
    if ctypes.get_last_error() == 183:  # ERROR_ALREADY_EXISTS
        api.CloseHandle(mutex)
        logging.info('already_running')
        return
    event = api.CreateEventW(None, True, False, EVENT_NAME)
    if not event:
        api.CloseHandle(mutex)
        raise ctypes.WinError(ctypes.get_last_error())
    last_sync = 0
    last_state = None

    def stopped():
        return api.WaitForSingleObject(event, 0) == 0

    logging.info('started serial=%s poll_seconds=%s resync_seconds=%s',
                 device_serial, POLL_SECONDS, RESYNC_SECONDS)
    try:
        while not stopped():
            try:
                port = find_device(device_serial)
                state = 'disconnected'
                if port and (audio is not None or weather is not None):
                    _watch_updates(port, device_serial, audio, weather, stopped)
                elif port:
                    result = synchronize(port, time.monotonic() - last_sync >= RESYNC_SECONDS)
                    state = 'connected ' + port
                    if result['synced']:
                        last_sync = time.monotonic()
                        logging.info('sync %s', json.dumps(result))
                else:
                    last_sync = 0
            except (serial.SerialException, OSError, RuntimeError, ValueError) as error:
                # Flashing/debuggers may own the port. Retry without disturbing them.
                state = 'waiting ' + str(error)
            if state != last_state:
                logging.info('%s', state)
                last_state = state
            api.WaitForSingleObject(event, POLL_SECONDS * 1000)
    finally:
        api.CloseHandle(event)
        api.CloseHandle(mutex)
        logging.info('stopped')


def stop():
    api = windows_api()
    event = api.OpenEventW(0x0002, False, EVENT_NAME)  # EVENT_MODIFY_STATE
    if not event:
        print('GL30 USB clock is not running')
        return
    try:
        if not api.SetEvent(event):
            raise ctypes.WinError(ctypes.get_last_error())
    finally:
        api.CloseHandle(event)
    print('GL30 USB clock stop requested')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('watch', 'once', 'stop'))
    parser.add_argument('--device-serial')
    parser.add_argument('--log', type=Path)
    parser.add_argument('--audio', action='store_true',
                        help='bridge GL30 volume and mute with the default Windows playback device')
    parser.add_argument('--weather-coords', type=float, nargs=2, metavar=('LAT', 'LON'),
                        help='send these coordinates to Open-Meteo for current weather')
    args = parser.parse_args()
    if args.action == 'stop':
        stop()
        return
    if not args.device_serial:
        parser.error('--device-serial is required to avoid writing to other boards')
    audio = None
    if args.audio:
        if sys.platform != 'win32':
            parser.error('--audio requires Windows')
        import windows_audio as audio
    weather = None
    if args.weather_coords is not None:
        from usb_weather import WeatherUpdates
        try:
            weather = WeatherUpdates(*args.weather_coords)
        except ValueError as error:
            parser.error(str(error))
    if args.log:
        args.log.parent.mkdir(parents=True, exist_ok=True)
        handler = RotatingFileHandler(args.log, maxBytes=1_000_000, backupCount=1, encoding='utf-8')
        logging.basicConfig(level=logging.INFO, handlers=[handler],
                            format='%(asctime)s %(levelname)s %(message)s')
    else:
        logging.basicConfig(level=logging.INFO, format='%(asctime)s %(message)s')
    if args.action == 'once':
        port = find_device(args.device_serial)
        if not port:
            raise RuntimeError('The selected GL30 USB device is not connected')
        print(json.dumps(synchronize(port, force=True, audio=audio, weather=weather)))
    else:
        watch(args.device_serial, audio=audio, weather=weather)


if __name__ == '__main__':
    main()
