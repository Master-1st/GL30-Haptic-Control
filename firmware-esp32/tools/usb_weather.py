"""Fetch validated current weather for coordinates supplied by the user."""

from http.client import HTTPException
import json
import logging
from queue import Empty, SimpleQueue
from threading import Thread
import time
from typing import NamedTuple
from urllib.parse import urlencode
from urllib.request import urlopen


UPDATE_SECONDS = 15 * 60
HTTP_TIMEOUT_SECONDS = 2
MAX_RESPONSE_BYTES = 4096


class CurrentWeather(NamedTuple):
    timestamp: int
    temperature_tenths: int
    humidity: int

    def is_fresh(self):
        now = time.time()
        return now - UPDATE_SECONDS <= self.timestamp <= now

    def command(self):
        return f'WEATHER {self.temperature_tenths} {self.humidity}\n'.encode('ascii')


class WeatherUpdates:
    def __init__(self, latitude, longitude):
        if not (-90 <= latitude <= 90 and -180 <= longitude <= 180):
            raise ValueError('latitude must be within ±90 and longitude within ±180')
        query = urlencode({'latitude': latitude, 'longitude': longitude,
                           'current': 'temperature_2m,relative_humidity_2m',
                           'temperature_unit': 'celsius', 'timeformat': 'unixtime',
                           'timezone': 'GMT'})
        self._url = 'https://api.open-meteo.com/v1/forecast?' + query
        self._next_request = 0
        self._thread = None
        self._results = SimpleQueue()
        self._latest = None

    def fetch(self):
        try:
            with urlopen(self._url, timeout=HTTP_TIMEOUT_SECONDS) as response:
                body = response.read(MAX_RESPONSE_BYTES + 1)
            if len(body) > MAX_RESPONSE_BYTES:
                raise ValueError('oversized response')
            data = json.loads(body)
            current = data.get('current') if isinstance(data, dict) else None
            if not isinstance(current, dict):
                raise ValueError('missing current weather')
            timestamp = current.get('time')
            temperature = current.get('temperature_2m')
            humidity = current.get('relative_humidity_2m')
            if (type(timestamp) is not int
                    or type(temperature) not in (int, float) or not -80 <= temperature <= 70
                    or type(humidity) not in (int, float) or not 0 <= humidity <= 100):
                raise ValueError('invalid current weather values')
            observation = CurrentWeather(timestamp, round(temperature * 10), round(humidity))
            if not observation.is_fresh():
                raise ValueError('stale or future current weather')
            return observation
        except (OSError, HTTPException, ValueError) as error:
            # Exceptions from HTTP clients may contain the request URL and coordinates.
            logging.info('weather update unavailable (%s)', type(error).__name__)
            return None

    def _collect(self):
        result = self.fetch()
        if result is not None:
            self._results.put(result)

    def poll(self):
        """Start a due request in the background and return fresh cached data, if any."""
        try:
            self._latest = self._results.get_nowait()
        except Empty:
            pass

        now = time.monotonic()
        if now >= self._next_request and (self._thread is None or not self._thread.is_alive()):
            self._next_request = now + UPDATE_SECONDS
            self._thread = Thread(target=self._collect, daemon=True)
            self._thread.start()
        return self._latest if self._latest is not None and self._latest.is_fresh() else None
