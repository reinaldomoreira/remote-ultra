/** What a device may do, from the least to the most. */
export const accessLevels = ['view', 'gamepad', 'full']

/** How long access can last. No end is 0, as in the API. */
export const durations = [
  { name: '2_hours', seconds: 2 * 60 * 60 },
  { name: '1_day', seconds: 24 * 60 * 60 },
  { name: '1_week', seconds: 7 * 24 * 60 * 60 },
  { name: 'no_end', seconds: 0 },
]
