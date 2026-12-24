/**
 * @file src/remote_ultra/desktop_texts.h
 * @brief Translations of the tray menu, its notifications, the pairing window and the warning at the start.
 */
#pragma once

namespace remote_ultra::desktop_texts {
  /**
   * @brief Translate a text to the language in the host's settings.
   *
   * @param english The text in English.
   * @return The translation, or `english` itself when there is none.
   */
  const char *translated(const char *english);
}  // namespace remote_ultra::desktop_texts
