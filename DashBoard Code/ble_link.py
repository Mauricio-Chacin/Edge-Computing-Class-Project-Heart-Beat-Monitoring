#==============================================================================
#  ble_link.py  |  BLE Connection and Packet Decoding
#------------------------------------------------------------------------------
#  Author:   Andrei
#  Date:     December 19, 2026
#
#  Description:
#  Connects the PC dashboard to the ESP32 over BLE and keeps the latest
#  readings in memory for dashboard.py to display.
#
#  - Connection: finds the device named "HeartBeatMonitor", subscribes to
#    its characteristic, and reconnects automatically every 3 s if the
#    connection drops.
#  - Decoding: turns each 24-byte packet (5 floats + alert reason byte +
#    3 padding bytes) back into named values; the layout must match
#    sensor_data_t in Drivers.h.
#  - History: keeps the last 120 s of readings and the alert events for the
#    charts. Nothing is saved to disk, for data privacy.
#  - Sessions: when data resumes after a gap of 5 s or more, the history is
#    cleared, since a new person is assumed.
#==============================================================================
import asyncio
import math
import struct
import time
from collections import deque
from dataclasses import dataclass, field

from bleak import BleakClient, BleakScanner

# Must match Drivers.h
DEVICE_NAME = "HeartBeatMonitor"
CHARACTERISTIC_UUID = "beb5483e-36e1-4688-b7f5-ea07361b26a8"

# Packet = sensor_data_t: 5 float32 + reasons byte + 3 padding bytes = 24
PACKET_FORMAT = "<5fB3x"
PACKET_SIZE = struct.calcsize(PACKET_FORMAT)   # 24
FIELDS = ("bpm_avg", "spo2_avg", "temp_avg", "bpm_std", "spo2_std")

# REASON_* bits from Drivers.h
REASON_TEXT = {
    0x01: "High heart rate",
    0x02: "Low heart rate",
    0x04: "Irregular heart rate",
    0x08: "Low oxygen",
    0x10: "High skin temperature",
    0x20: "Low skin temperature",
}

UPDATE_HZ = 1                 # ESP32 sends one packet per second
HISTORY_SECONDS = 120         # how much history the charts show
HISTORY_LEN = UPDATE_HZ * HISTORY_SECONDS
NEW_SESSION_GAP_S = 5.0       # data resuming after this long = new person, clear graphs


def _history():
    return deque(maxlen=HISTORY_LEN)


@dataclass
class LinkState:
    status: str = "Starting"
    latest: dict | None = None
    last_update: float | None = None
    session_start: float | None = None                 # when the current person's data began
    packets: int = 0
    reasons: int = 0                                   # current REASON_* bitmask
    events: deque = field(default_factory=_history)    # (time, reasons) when an alert starts/changes
    times: deque = field(default_factory=_history)
    history: dict = field(default_factory=lambda: {f: _history() for f in FIELDS})


state = LinkState()


def describe_reasons(mask: int) -> str:
    """Bitmask -> readable text, e.g. 'High heart rate, Low oxygen'."""
    names = [text for bit, text in REASON_TEXT.items() if mask & bit]
    return ", ".join(names) if names else "Unusual reading"


def decode_packet(data: bytes) -> dict | None:
    """Turn the 24 raw bytes into named values (NaN = no value)."""
    if len(data) != PACKET_SIZE:
        return None
    *values, reasons = struct.unpack(PACKET_FORMAT, data)
    packet = dict(zip(FIELDS, values))
    packet["reasons"] = reasons
    return packet


def _start_new_session(now: float):
    """Wipe the graphs and alert state for a new person."""
    state.times.clear()
    for name in FIELDS:
        state.history[name].clear()
    state.events.clear()
    state.reasons = 0
    state.session_start = now


def _on_notify(_sender, data: bytearray):
    packet = decode_packet(bytes(data))
    if packet is None:
        return

    # A "no value" packet (all NaN) means the finger came off: keep the graphs as they are
    if all(math.isnan(packet[name]) for name in FIELDS):
        return

    now = time.time()

    # Data resuming after a gap = a new person: start the graphs over
    if state.last_update is None or now - state.last_update >= NEW_SESSION_GAP_S:
        _start_new_session(now)

    # Record an event only when an alert starts or its reasons change
    reasons = packet["reasons"]
    if reasons and reasons != state.reasons:
        state.events.append((now, reasons))
    state.reasons = reasons

    state.latest = packet
    state.last_update = now
    state.packets += 1
    state.times.append(now)
    for name in FIELDS:                                # history only for the 5 numbers
        state.history[name].append(packet[name])


async def ble_loop():
    """Runs forever: find the ESP32, connect, stream, reconnect if lost."""
    while True:
        try:
            state.status = "Searching"
            device = await BleakScanner.find_device_by_name(DEVICE_NAME, timeout=10.0)
            if device is None:
                state.status = "Not found"
            else:
                state.status = "Connecting"
                lost = asyncio.Event()
                async with BleakClient(
                    device,
                    disconnected_callback=lambda _client: lost.set(),
                    winrt={"use_cached_services": False},
                ) as client:
                    await asyncio.sleep(1.0)          # let Windows finish discovery
                    await client.start_notify(CHARACTERISTIC_UUID, _on_notify)
                    state.status = "Connected"
                    await lost.wait()                 # sleep until disconnected
                state.status = "Disconnected"
        except Exception as e:                        # keep the loop alive
            state.status = f"Error: {e}"[:80]
        await asyncio.sleep(3)                        # pause before retrying