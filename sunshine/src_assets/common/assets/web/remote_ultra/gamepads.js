/**
 * @brief Name the gamepad driver that the host really uses: on Windows it moves every other setting to ViGEmBus.
 *
 * @param {string} platform Host platform.
 * @param {string} [configured] The `gamepad_driver` setting.
 * @return {string} Driver in use; empty when the setting is empty on another platform.
 */
export function gamepadDriver(platform, configured) {
  return platform === 'windows' && configured !== 'none' ? 'vigembus' : configured || ''
}
