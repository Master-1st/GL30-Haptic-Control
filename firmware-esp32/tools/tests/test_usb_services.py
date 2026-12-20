from contextlib import nullcontext
import ctypes
import io
import json
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, call, patch
from urllib.parse import parse_qs, urlsplit

from test_usb_clock import FakeSerial
import usb_clock
import usb_weather
import windows_audio


NOW = 1_800_000_000


class UsbServiceTests(unittest.TestCase):
    def test_once_does_not_open_a_nonmatching_usb_device(self):
        ports = [
            SimpleNamespace(device='COM4', vid=0x0483, pid=0x1001, serial_number='BOARD'),
            SimpleNamespace(device='COM5', vid=0x303A, pid=0x0001, serial_number='BOARD'),
            SimpleNamespace(device='COM6', vid=0x303A, pid=0x1001, serial_number=None),
            SimpleNamespace(device='COM7', vid=0x303A, pid=0x1001, serial_number='OTHER'),
        ]
        argv = ['usb_clock.py', 'once', '--device-serial', 'BOARD']
        with patch.object(sys, 'argv', argv), \
                patch.object(usb_clock.list_ports, 'comports', return_value=ports), \
                patch.object(usb_clock.serial, 'Serial') as serial_port, \
                patch.object(usb_clock.logging, 'basicConfig'):
            with self.assertRaisesRegex(RuntimeError, 'selected GL30 USB device'):
                usb_clock.main()
        serial_port.assert_not_called()

    def test_malformed_firmware_status_does_not_start_opt_in_services(self):
        connection = FakeSerial(valid=True, epoch=True)  # A JSON Boolean is not a Unix timestamp.
        audio = Mock()
        weather = Mock()
        with patch.object(usb_clock.serial, 'Serial', return_value=connection):
            with self.assertRaisesRegex(RuntimeError, 'clock status'):
                usb_clock.synchronize('COM11', audio=audio, weather=weather)
        self.assertEqual(connection.commands, [b'STATUS\n'])
        self.assertEqual(audio.mock_calls, [])
        self.assertEqual(weather.mock_calls, [])

    def test_volume_bridge_drops_boot_events_and_matches_whole_lines(self):
        connection = FakeSerial()
        connection.buffer.extend(b'GL30_VOLUME 99 1\n')
        console = usb_clock._Console(connection)
        audio = Mock()
        audio.get_volume.return_value = (36, True)
        usb_clock._sync_volume(console, audio)
        self.assertEqual(connection.commands, [b'VOLUME 36 1\n'])

        connection.buffer.extend(b'x' * (usb_clock.MAX_LINE_BYTES + 4096) + b'GL30_VOLUME 42 1\n')
        connection.buffer.extend(
            b'noise GL30_VOLUME 42 1\nGL30_VOLUME 42 0 trailing\n'
            b'GL30_VOLUME -1 0\nGL30_VOLUME 101 0\nGL30_VOLUME 42 2\n'
            b'GL30_VOLUME 0 0\r\nGL30_VOLUME 100 1\nGL30_STATUS {}\n'
        )
        with patch.object(usb_clock.time, 'monotonic', side_effect=range(50)):
            self.assertIn(b'GL30_STATUS {}', list(console.lines(40)))
        self.assertEqual(audio.set_volume.call_args_list, [call(0, False), call(100, True)])


class WindowsAudioTests(unittest.TestCase):
    def test_read_converts_endpoint_scalar_and_mute_to_usb_values(self):
        values = {windows_audio._GET_VOLUME_SCALAR: 0.374, windows_audio._GET_MUTE: 1}

        def read_endpoint(_endpoint, slot, _operation, arg_types, args):
            ctypes.cast(args[0], arg_types[0]).contents.value = values[slot]

        with patch.object(windows_audio, '_default_volume_endpoint', return_value=nullcontext(None)), \
                patch.object(windows_audio, '_call', side_effect=read_endpoint):
            self.assertEqual(windows_audio.get_volume(), (37, True))

    def test_write_converts_percent_to_scalar_and_orders_mute_safely(self):
        with patch.object(windows_audio, '_default_volume_endpoint', return_value=nullcontext(None)), \
                patch.object(windows_audio, '_call') as endpoint:
            windows_audio.set_volume(37, True)
            windows_audio.set_volume(80, False)

        self.assertEqual([(request.args[1], request.args[4]) for request in endpoint.call_args_list], [
            (windows_audio._SET_MUTE, (True, None)),
            (windows_audio._SET_VOLUME_SCALAR, (0.37, None)),
            (windows_audio._SET_VOLUME_SCALAR, (0.80, None)),
            (windows_audio._SET_MUTE, (False, None)),
        ])


def weather_response(timestamp):
    return io.BytesIO(json.dumps({'current': {
        'time': timestamp, 'temperature_2m': -3.74, 'relative_humidity_2m': 68.6,
    }}).encode('ascii'))


class WeatherTests(unittest.TestCase):
    def setUp(self):
        self.clock = SimpleNamespace(time=Mock(return_value=NOW), monotonic=lambda: 0.0)
        time_patch = patch.object(usb_weather, 'time', self.clock)
        time_patch.start()
        self.addCleanup(time_patch.stop)
        self.updates = usb_weather.WeatherUpdates(10.5, 20.25)

    def test_weather_requests_celsius_and_formats_tenths_and_percent(self):
        with patch.object(usb_weather, 'urlopen', return_value=weather_response(NOW)) as request:
            observation = self.updates.fetch()
        query = parse_qs(urlsplit(request.call_args.args[0]).query)
        self.assertEqual(query['temperature_unit'], ['celsius'])
        self.assertEqual(query['timeformat'], ['unixtime'])
        self.assertEqual(observation.command(), b'WEATHER -37 69\n')

    def test_fetch_rejects_expired_and_future_observations(self):
        for timestamp in (NOW - 901, NOW + 1):
            with self.subTest(timestamp=timestamp), \
                    patch.object(usb_weather, 'urlopen', return_value=weather_response(timestamp)):
                self.assertIsNone(self.updates.fetch())

    def test_cached_weather_expires_after_fifteen_minutes(self):
        observation = usb_weather.CurrentWeather(NOW, -37, 69)

        def synchronous_thread(*, target, daemon):
            return SimpleNamespace(start=target, is_alive=lambda: False)

        with patch.object(usb_weather, 'Thread', side_effect=synchronous_thread), \
                patch.object(self.updates, 'fetch', return_value=observation) as fetch:
            self.updates.poll()
            self.clock.time.return_value = NOW + 900
            self.assertEqual(self.updates.poll(), observation)
            self.clock.time.return_value = NOW + 901
            self.assertIsNone(self.updates.poll())
        fetch.assert_called_once()


if __name__ == '__main__':
    unittest.main()
