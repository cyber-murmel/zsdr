// SPDX-License-Identifier: GPL-3.0-or-later
// GET /info of the board: rates, gains and frequency range. The protocol major version must match.
export const SUPPORTED_MAJOR = "1";

export async function fetch_info(url = "/info") {
  const response = await fetch(url);
  if (!response.ok) throw new Error(`/info answered ${response.status}`);
  const info = await response.json();
  const major = String(info.proto).split(".")[0];
  if (major !== SUPPORTED_MAJOR) {
    throw new Error(`board speaks protocol ${info.proto}, this page needs ${SUPPORTED_MAJOR}.x: update the firmware (${info.fw})`);
  }
  return info;
}
