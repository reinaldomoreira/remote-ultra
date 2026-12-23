/**
 * @brief Name the gamepad driver that the host really uses: on Windows it moves every other setting to ViGEmBus,
 *        and a Mac has none.
 *
 * @param {string} platform Host platform.
 * @param {string} [configured] The `gamepad_driver` setting.
 * @return {string} Driver in use; empty when the setting is empty on another platform.
 */
export function gamepadDriver(platform, configured) {
  if (platform === 'macos') {
    return 'none'
  }
  return platform === 'windows' && configured !== 'none' ? 'vigembus' : configured || ''
}

/** Settings a Mac host doesn't show. `controller` is not here: a search for "controller" finds the sentence that says why. */
export const gamepadOptions = [
  'gamepad_driver',
  'gamepad',
  'ds4_back_as_touchpad_click',
  'motion_as_ds4',
  'touchpad_as_ds4',
  'virtualhid_randomize_mac',
  'back_button_timeout',
]
