/**
 * @file src/remote_ultra/windows/attention_service.h
 * @brief How the host asks its service, tools/sunshinesvc.cpp, to press Ctrl+Alt+Del: Windows takes it only from a service.
 */
#pragma once

// standard includes
#include <string>

// platform includes
#include <Windows.h>

namespace remote_ultra::secure_attention {
  /// Environment variable with the handle of the event. The event has no name, so that no other program can set it.
  constexpr auto EVENT_VARIABLE = L"REMOTE_ULTRA_ATTENTION_EVENT";

  /**
   * @brief Create the event that the host sets. The service calls this before it starts the host.
   *
   * @return Inheritable event, or null on failure: then the host offers no Ctrl+Alt+Del.
   */
  inline HANDLE create_event() {
    SECURITY_ATTRIBUTES attributes {sizeof(attributes), nullptr, TRUE};
    const auto event = CreateEventW(&attributes, FALSE, FALSE, nullptr);
    if (event) {
      SetEnvironmentVariableW(EVENT_VARIABLE, std::to_wstring(HandleToULong(event)).c_str());
    }
    return event;
  }

  /**
   * @brief Press Ctrl+Alt+Del at the console. Only for the service.
   */
  inline void send() {
    // Loaded here because MinGW has no import library for it.
    if (const auto library = LoadLibraryExW(L"sas.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
      if (const auto send_sas = reinterpret_cast<void(WINAPI *)(BOOL)>(reinterpret_cast<void *>(GetProcAddress(library, "SendSAS")))) {
        send_sas(FALSE);
      }
      FreeLibrary(library);
    }
  }
}  // namespace remote_ultra::secure_attention
