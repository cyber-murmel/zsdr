// SPDX-License-Identifier: GPL-3.0-or-later
// The 2.4 GHz channel plans as a data table, an overlay for the spectrum and the presets of the controls.

const WIFI_CHANNEL_WIDTH_HZ = 22e6;

export const WIFI_CHANNELS = Array.from({ length: 14 }, (_, i) => ({
  number: i + 1,
  center_hz: i < 13 ? (2412 + 5 * i) * 1e6 : 2484e6,
}));

// BLE channel numbers: advertising 37, 38, 39 at 2402, 2426, 2480 MHz; data channels 0 to 36 fill the gaps in
// 2 MHz steps.
const BLE_ADVERTISING = { 37: 2402e6, 38: 2426e6, 39: 2480e6 };
export const BLE_CHANNELS = (() => {
  const channels = [];
  let data_channel = 0;
  for (let step = 0; step < 40; step++) {
    const center_hz = (2402 + 2 * step) * 1e6;
    const advertising = Object.entries(BLE_ADVERTISING).find(([, hz]) => hz === center_hz);
    channels.push({ number: advertising ? Number(advertising[0]) : data_channel++, center_hz,
      advertising: !!advertising });
  }
  return channels;
})();

export const ZIGBEE_CHANNELS = Array.from({ length: 16 }, (_, i) => ({
  number: 11 + i,
  center_hz: (2405 + 5 * i) * 1e6,
}));

// Presets for the frequency control: the channels one usually wants to look at.
export const PRESETS = [
  { label: "WiFi 1", center_hz: 2412e6 }, { label: "WiFi 6", center_hz: 2437e6 },
  { label: "WiFi 11", center_hz: 2462e6 }, { label: "BLE adv 37", center_hz: 2402e6 },
  { label: "BLE adv 38", center_hz: 2426e6 }, { label: "BLE adv 39", center_hz: 2480e6 },
  { label: "802.15.4 ch 15", center_hz: 2425e6 }, { label: "802.15.4 ch 26", center_hz: 2480e6 },
  { label: "Band middle", center_hz: 2441e6 },
];

function make_mark(className, text, title) {
  const mark = document.createElement("div");
  mark.className = "band-mark " + className;
  mark.textContent = text;
  mark.title = title;
  return mark;
}

// All marks, with the frequency range each one covers.
function build_marks() {
  const marks = [];
  for (const channel of WIFI_CHANNELS) {
    marks.push({ group: "wifi", lane: 0, low_hz: channel.center_hz - WIFI_CHANNEL_WIDTH_HZ / 2,
      high_hz: channel.center_hz + WIFI_CHANNEL_WIDTH_HZ / 2,
      element: make_mark("wifi", String(channel.number), `WiFi channel ${channel.number}, ${channel.center_hz / 1e6} MHz`) });
  }
  for (const channel of BLE_CHANNELS) {
    marks.push({ group: "ble", lane: 1, low_hz: channel.center_hz - 1e6, high_hz: channel.center_hz + 1e6,
      element: make_mark(channel.advertising ? "ble adv" : "ble", String(channel.number),
        `BLE channel ${channel.number}, ${channel.center_hz / 1e6} MHz`) });
  }
  for (const channel of ZIGBEE_CHANNELS) {
    marks.push({ group: "zigbee", lane: 2, low_hz: channel.center_hz - 1e6, high_hz: channel.center_hz + 1e6,
      element: make_mark("zigbee", String(channel.number), `802.15.4 channel ${channel.number}, ${channel.center_hz / 1e6} MHz`) });
  }
  return marks;
}

export class BandOverlay {
  constructor(container) {
    this.container = container;
    this.marks = build_marks();
    this.enabled = { wifi: true, ble: true, zigbee: true };
    for (const mark of this.marks) container.appendChild(mark.element);
  }

  set_group_enabled(group, enabled) {
    this.enabled[group] = enabled;
  }

  // The display shows [low_hz, high_hz]; marks outside it or of a disabled group are hidden.
  layout(low_hz, high_hz) {
    const span_hz = high_hz - low_hz;
    for (const mark of this.marks) {
      const left = (mark.low_hz - low_hz) / span_hz;
      const right = (mark.high_hz - low_hz) / span_hz;
      const visible = this.enabled[mark.group] && right > 0 && left < 1;
      mark.element.hidden = !visible;
      if (!visible) continue;
      mark.element.style.left = `${left * 100}%`;
      mark.element.style.width = `${(right - left) * 100}%`;
      mark.element.style.top = `${mark.lane * 14}px`;
    }
  }
}
