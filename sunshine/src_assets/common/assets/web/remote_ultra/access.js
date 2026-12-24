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

/**
 * @brief Tell whether the host keeps a device only since it left its account, which switched the device off.
 *
 * @param {object} client Paired device.
 * @return {boolean} Whether it does. `before_leaving` is the switch that joining again restores.
 */
export function isKept(client) {
  return client.before_leaving !== undefined
}

/**
 * @brief Tell whether removing a device lets it come back with more access than it has.
 *
 * @param {object} client Paired device.
 * @return {boolean} Whether only its entry keeps it limited when the host joins its account again.
 */
export function losesLimits(client) {
  return isKept(client) && (!client.before_leaving || client.access !== 'full' || client.expires_at !== 0)
}

/** How long access can last. No end is 0, as in the API. */
export const durations = [
  { name: '2_hours', seconds: 2 * 60 * 60 },
  { name: '1_day', seconds: 24 * 60 * 60 },
  { name: '1_week', seconds: 7 * 24 * 60 * 60 },
  { name: 'no_end', seconds: 0 },
]
