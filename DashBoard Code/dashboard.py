#==============================================================================
#  dashboard.py  |  Live PC Dashboard
#------------------------------------------------------------------------------
#  Author:   Andrei
#  Date:     December 19, 2026
#
#  Description:
#  Web dashboard for the HeartBeatMonitor, built with NiceGUI. Run with
#  "python dashboard.py"; it opens in the browser at http://localhost:8080
#  and starts the BLE connection from ble_link.py in the background.
#
#  - Value panels: current BPM, SpO2 and temperature, with the standard
#    deviation under BPM and SpO2.
#  - Charts: the last 2 minutes of each reading, stacked and linked so that
#    hovering one shows all three values at that moment.
#  - Alerts: a gold marker is placed on all three charts when an alert starts
#    or its reasons change; hovering shows the cause.
#  - Status: the header shows the connection state, packet count and time of
#    the last packet. "Pause charts" freezes the charts for inspection.
#  - Style: colour palette and Libron font (OFL), loaded from the local
#    fonts/ folder.
#==============================================================================
import asyncio
import json
import math
import time
from pathlib import Path

from nicegui import app, ui

import ble_link
from ble_link import state

# Palette: https://coolors.co/ffffff-fff8e8-fcd581-d52941-990d35
WHITE   = "#FFFFFF"
CREAM   = "#FFF8E8"
GOLD    = "#FCD581"
RED     = "#D52941"
CRIMSON = "#990D35"

# Font: Libron (OFL), served from the local fonts/ folder
FONT_DIR = Path(__file__).parent / "fonts"
FONT_STACK = "'Libron', Georgia, serif"
app.add_static_files("/fonts", FONT_DIR)

FONT_CSS = f"""
@font-face {{
    font-family: 'Libron';
    src: url('/fonts/Libron-Regular.woff2') format('woff2');
    font-weight: 400; font-style: normal;
}}
@font-face {{
    font-family: 'Libron';
    src: url('/fonts/Libron-Bold.woff2') format('woff2');
    font-weight: 700; font-style: normal;
}}
@font-face {{
    font-family: 'Libron';
    src: url('/fonts/Libron-Italic.woff2') format('woff2');
    font-weight: 400; font-style: italic;
}}
@font-face {{
    font-family: 'Libron';
    src: url('/fonts/Libron-BoldItalic.woff2') format('woff2');
    font-weight: 700; font-style: italic;
}}
body, .q-toggle__label {{
    font-family: {FONT_STACK};
}}
"""

STALE_AFTER_S = 3.0      # "no data" warning if nothing arrives for this long
HEADER_PX = 44

PAGE_PAD_PX = 20         # space around the edge of the page
GAP_PX = 14              # space between boxes
RADIUS_PX = 18           # corner roundness
SHADOW = "0 4px 14px rgba(153, 13, 53, 0.12)"   # soft crimson shadow

METRICS = [
    # key,        title,          unit,  digits, std key,    line colour
    ("bpm_avg",  "Heart rate",    "BPM", 0,      "bpm_std",  RED),
    ("spo2_avg", "Blood oxygen",  "%",   1,      "spo2_std", CRIMSON),
    ("temp_avg", "Temperature",   "°C",  2,      None,       GOLD),
]

# Three stacked plots in one chart, lined up with the three value panels
GRID_TOPS = ["3%", "36%", "69%"]
GRID_HEIGHT = "26%"

# Alert marker: gold dot with crimson outline, visible on every line colour
MARKER = {
    "symbol": "circle",
    "symbolSize": 11,
    "itemStyle": {"color": GOLD, "borderColor": CRIMSON, "borderWidth": 2},
}

# Status badge colours: (background, text)
STATUS_STYLES = {
    "ok":   (GOLD, CRIMSON),
    "wait": (CREAM, CRIMSON),
    "bad":  (RED, WHITE),
}

# Hover box: time, all three values, and the alert reason if this moment has a marker
_UNITS = {title: [digits, unit] for _key, title, unit, digits, _std, _c in METRICS}
TOOLTIP_JS = """params => {
    const fmt = %s;
    if (!params.length) return '';
    let html = new Date(params[0].value[0]).toLocaleTimeString();
    let reason = null;
    for (const p of params) {
        const [digits, unit] = fmt[p.seriesName];
        const v = p.value[1];
        html += '<br/>' + p.marker + p.seriesName + ': ' +
                (v == null ? '--' : v.toFixed(digits) + ' ' + unit);
        if (p.data && p.data.reason) reason = p.data.reason;
    }
    if (reason) html += '<br/><b>Alert:</b> ' + reason;
    return html;
}""" % json.dumps(_UNITS)


def fmt(value, digits):
    if value is None or math.isnan(value):
        return "--"
    return f"{value:.{digits}f}"


def chart_options():
    grids, x_axes, y_axes, series = [], [], [], []
    for i, (key, title, unit, digits, _std, color) in enumerate(METRICS):
        is_bottom = i == len(METRICS) - 1
        grids.append({"left": 60, "right": 24, "top": GRID_TOPS[i], "height": GRID_HEIGHT})
        x_axes.append({
            "type": "time",
            "gridIndex": i,
            "axisLabel": {"show": is_bottom, "color": CRIMSON},
            "axisLine": {"lineStyle": {"color": CRIMSON}},
            "splitLine": {"show": False},
        })
        y_axes.append({
            "type": "value",
            "gridIndex": i,
            "scale": True,
            "name": unit,
            "nameTextStyle": {"color": CRIMSON},
            "axisLabel": {"color": CRIMSON},
            "splitLine": {"lineStyle": {"color": CREAM}},
        })
        line = {
            "name": title,
            "type": "line",
            "xAxisIndex": i,
            "yAxisIndex": i,
            "color": color,
            "lineStyle": {"width": 3 if color == GOLD else 2},
            # No dots on normal points; alert points set their own symbol
            "symbol": "none",
            "showSymbol": True,
            "showAllSymbol": True,
            "data": [],
        }
        if color == GOLD:   # gold needs a fill to stand out on white
            line["areaStyle"] = {"color": GOLD, "opacity": 0.45}
        series.append(line)

    return {
        "animation": False,
        "backgroundColor": "transparent",
        "textStyle": {"fontFamily": FONT_STACK},
        "grid": grids,
        "xAxis": x_axes,
        "yAxis": y_axes,
        "series": series,
        # Hovering one plot moves the marker on all three
        "axisPointer": {
            "link": [{"xAxisIndex": "all"}],
            "lineStyle": {"color": GOLD, "width": 2},
            "label": {"backgroundColor": CRIMSON, "fontFamily": FONT_STACK},
        },
        "tooltip": {
            "trigger": "axis",
            "backgroundColor": CREAM,
            "borderColor": CRIMSON,
            "textStyle": {"color": CRIMSON, "fontFamily": FONT_STACK},
            ":formatter": TOOLTIP_JS,
        },
    }


@ui.page("/")
def index():
    ui.add_css(FONT_CSS)
    ui.query("body").style(f"background-color: {CREAM}")
    ui.query(".nicegui-content").style(f"padding: {PAGE_PAD_PX}px; gap: {GAP_PX}px")

    # ---- Slim header ----
    with ui.header().classes("items-center justify-between py-1 px-4").style(
        f"background-color: {CRIMSON}; height: {HEADER_PX}px"
    ):
        ui.label("Heart Beat Monitor").classes("text-base font-bold").style(f"color: {WHITE}")
        with ui.row().classes("items-center gap-4 no-wrap"):
            with ui.row().classes("items-center gap-1 no-wrap"):
                ui.element("div").style(
                    f"width: 10px; height: 10px; border-radius: 50%; "
                    f"background: {GOLD}; border: 2px solid {WHITE}"
                )
                ui.label("alert started (hover for reason)").classes("text-xs").style(f"color: {CREAM}")
            info = ui.label("").classes("text-xs").style(f"color: {CREAM}")
            paused = ui.switch("Pause charts").props("dense color=amber-3 keep-color") \
                .classes("text-xs").style(f"color: {CREAM}")
            status = ui.label("Starting").classes("text-xs font-bold px-2 py-0.5 rounded")

    # ---- Body: value panels (left) + linked charts (right) ----
    body_height = f"calc(100vh - {HEADER_PX}px - {2 * PAGE_PAD_PX}px)"
    with ui.row().classes("w-full no-wrap").style(f"height: {body_height}; gap: {GAP_PX}px"):
        panels = {}
        with ui.column().classes("h-full").style(f"width: 190px; gap: {GAP_PX}px"):
            for key, title, unit, digits, std_key, color in METRICS:
                with ui.card().classes("w-full flex-1 justify-center gap-1 px-4 py-2").style(
                    f"background-color: {WHITE}; border-radius: {RADIUS_PX}px; "
                    f"box-shadow: {SHADOW}"
                ):
                    with ui.row().classes("items-center gap-2"):
                        ui.element("div").style(   # coloured dot matching the line colour
                            f"width: 10px; height: 10px; border-radius: 50%; background: {color}"
                        )
                        ui.label(title).classes("text-sm").style(f"color: {CRIMSON}")
                    with ui.row().classes("items-baseline gap-1"):
                        value = ui.label("--").classes("text-3xl font-bold").style(f"color: {CRIMSON}")
                        ui.label(unit).classes("text-sm").style(f"color: {CRIMSON}")
                    sub = ui.label("").classes("text-xs italic").style(f"color: {RED}")
                panels[key] = (value, sub)

        with ui.card().classes("h-full flex-1 p-2 overflow-hidden").style(
            f"background-color: {WHITE}; border-radius: {RADIUS_PX}px; box-shadow: {SHADOW}"
        ):
            chart = ui.echart(chart_options()).classes("w-full").style("height: 100%")

    def refresh():
        # Status badge
        text = state.status
        if text == "Connected":
            kind = "ok"
        elif text in ("Starting", "Searching", "Connecting"):
            kind = "wait"
        else:
            kind = "bad"
        if text == "Connected" and (
            state.last_update is None or time.time() - state.last_update > STALE_AFTER_S
        ):
            text, kind = "Connected, no data", "wait"
        bg, fg = STATUS_STYLES[kind]
        status.text = text
        status.style(replace=f"background-color: {bg}; color: {fg}")

        # Packet info
        if state.last_update:
            last = time.strftime("%H:%M:%S", time.localtime(state.last_update))
            info.text = f"{state.packets} packets · last {last}"

        # Value panels (always live)
        p = state.latest
        if p:
            for key, title, unit, digits, std_key, color in METRICS:
                value_label, sub_label = panels[key]
                value_label.text = fmt(p[key], digits)
                sub_label.text = f"± {fmt(p[std_key], 1)} std. dev." if std_key else "average"

        # Charts (skipped while paused; NaN becomes a gap)
        if paused.value:
            return
        events = {t: ble_link.describe_reasons(mask) for t, mask in state.events}
        for i, (key, *_rest) in enumerate(METRICS):
            points = []
            for t, v in zip(state.times, state.history[key]):
                point = {"value": [t * 1000, None if math.isnan(v) else v]}
                reason = events.get(t)
                if reason:                       # alert started/changed here
                    point.update(MARKER)
                    point["reason"] = reason
                points.append(point)
            chart.options["series"][i]["data"] = points
        chart.update()

    ui.timer(0.5, refresh)


# ---- Start the BLE loop with the web server, stop it on exit ----
_ble_task = None

def start_ble():
    global _ble_task
    _ble_task = asyncio.get_running_loop().create_task(ble_link.ble_loop())

def stop_ble():
    if _ble_task:
        _ble_task.cancel()

app.on_startup(start_ble)
app.on_shutdown(stop_ble)

ui.run(title="Heart Beat Monitor", reload=False)