"""Read and set the master volume of the default Windows playback endpoint."""

from contextlib import contextmanager
import ctypes
from ctypes import wintypes
from uuid import UUID


class _GUID(ctypes.Structure):
    _fields_ = [('data1', ctypes.c_uint32), ('data2', ctypes.c_uint16),
                ('data3', ctypes.c_uint16), ('data4', ctypes.c_ubyte * 8)]


_CLSID_ENUMERATOR = _GUID.from_buffer_copy(UUID('BCDE0395-E52F-467C-8E3D-C4579291692E').bytes_le)
_IID_ENUMERATOR = _GUID.from_buffer_copy(UUID('A95664D2-9614-4F35-A746-DE8DB63617E6').bytes_le)
_IID_VOLUME = _GUID.from_buffer_copy(UUID('5CDF2C82-841E-4546-9722-0CF74078229A').bytes_le)
_CLSCTX_ALL = 0x17
_COINIT_MULTITHREADED = 0
_RPC_E_CHANGED_MODE = 0x80010106
_E_RENDER = 0
_E_CONSOLE = 0

# Vtable slots from the Windows SDK headers mmdeviceapi.h and endpointvolume.h.
_RELEASE = 2
_GET_DEFAULT_ENDPOINT = 4
_ACTIVATE = 3
_SET_VOLUME_SCALAR = 7
_GET_VOLUME_SCALAR = 9
_SET_MUTE = 14
_GET_MUTE = 15


def _check(result, operation):
    if result < 0:
        raise OSError(f'{operation} failed (HRESULT 0x{result & 0xffffffff:08x})')


def _invoke(interface, slot, result_type, arg_types=(), args=()):
    table = ctypes.cast(interface, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))).contents
    method = ctypes.WINFUNCTYPE(result_type, ctypes.c_void_p, *arg_types)(table[slot])
    return method(interface, *args)


def _call(interface, slot, operation, arg_types, args):
    _check(_invoke(interface, slot, ctypes.c_int32, arg_types, args), operation)


@contextmanager
def _default_volume_endpoint():
    ole32 = ctypes.WinDLL('ole32')
    ole32.CoInitializeEx.argtypes = (ctypes.c_void_p, wintypes.DWORD)
    ole32.CoInitializeEx.restype = ctypes.c_int32
    ole32.CoCreateInstance.argtypes = (ctypes.POINTER(_GUID), ctypes.c_void_p,
                                      wintypes.DWORD, ctypes.POINTER(_GUID),
                                      ctypes.POINTER(ctypes.c_void_p))
    ole32.CoCreateInstance.restype = ctypes.c_int32
    ole32.CoUninitialize.argtypes = ()
    ole32.CoUninitialize.restype = None

    result = ole32.CoInitializeEx(None, _COINIT_MULTITHREADED)
    # A caller may already have initialized this thread in an STA.
    initialized_here = (result & 0xffffffff) != _RPC_E_CHANGED_MODE
    if initialized_here:
        _check(result, 'CoInitializeEx')

    enumerator, endpoint, volume = (ctypes.c_void_p() for _ in range(3))
    try:
        _check(ole32.CoCreateInstance(ctypes.byref(_CLSID_ENUMERATOR), None, _CLSCTX_ALL,
                                      ctypes.byref(_IID_ENUMERATOR), ctypes.byref(enumerator)),
               'Create the audio device enumerator')
        _call(enumerator, _GET_DEFAULT_ENDPOINT, 'Get the default playback device',
              (ctypes.c_int, ctypes.c_int, ctypes.POINTER(ctypes.c_void_p)),
              (_E_RENDER, _E_CONSOLE, ctypes.byref(endpoint)))
        _call(endpoint, _ACTIVATE, 'Open the endpoint volume control',
              (ctypes.POINTER(_GUID), wintypes.DWORD, ctypes.c_void_p,
               ctypes.POINTER(ctypes.c_void_p)),
              (ctypes.byref(_IID_VOLUME), _CLSCTX_ALL, None, ctypes.byref(volume)))
        yield volume
    finally:
        for interface in (volume, endpoint, enumerator):
            if interface:
                _invoke(interface, _RELEASE, wintypes.ULONG)
        if initialized_here:
            ole32.CoUninitialize()


def get_volume():
    """Return the endpoint's volume percent and mute flag."""
    with _default_volume_endpoint() as endpoint:
        level, muted = ctypes.c_float(), wintypes.BOOL()
        _call(endpoint, _GET_VOLUME_SCALAR, 'Read the playback volume',
              (ctypes.POINTER(ctypes.c_float),), (ctypes.byref(level),))
        _call(endpoint, _GET_MUTE, 'Read the playback mute state',
              (ctypes.POINTER(wintypes.BOOL),), (ctypes.byref(muted),))
        return round(level.value * 100), bool(muted.value)


def set_volume(percent, muted):
    """Apply the volume percent and mute flag to the current default endpoint."""
    with _default_volume_endpoint() as endpoint:
        if muted:
            _call(endpoint, _SET_MUTE, 'Mute the playback device',
                  (wintypes.BOOL, ctypes.c_void_p), (True, None))
        _call(endpoint, _SET_VOLUME_SCALAR, 'Set the playback volume',
              (ctypes.c_float, ctypes.c_void_p), (percent / 100, None))
        if not muted:
            _call(endpoint, _SET_MUTE, 'Unmute the playback device',
                  (wintypes.BOOL, ctypes.c_void_p), (False, None))
