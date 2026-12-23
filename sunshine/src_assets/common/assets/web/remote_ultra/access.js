/** What a device may do, from the least to the most. */
const accessLevels = ['view', 'gamepad', 'full']

/**
 * @brief List the levels to offer: a Mac host has no gamepads, but a device may already have that level.
 *
 * @param {string} platform Host platform.
 * @param {string} [current] Level of the device.
 * @return {string[]} Levels, from the least to the most.
 */
export function offeredLevels(platform, current) {
  return accessLevels.filter(level => level !== 'gamepad' || platform !== 'macos' || current === level)
}

/** How long access can last. No end is 0, as in the API. */
export const durations = [
  { name: '2_hours', seconds: 2 * 60 * 60 },
  { name: '1_day', seconds: 24 * 60 * 60 },
  { name: '1_week', seconds: 7 * 24 * 60 * 60 },
  { name: 'no_end', seconds: 0 },
]
