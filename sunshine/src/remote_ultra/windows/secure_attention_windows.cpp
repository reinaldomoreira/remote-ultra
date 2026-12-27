/**
 * @file src/remote_ultra/windows/secure_attention_windows.cpp
 * @brief Asks our service to press Ctrl+Alt+Del and keeps the Windows policy that allows it.
 */
// standard includes
#include <array>
#include <cwchar>

// local includes
#include "src/config.h"
#include "src/logging.h"
#include "src/remote_ultra/secure_attention.h"

// platform includes, after Winsock, which the server's headers bring
#include "attention_service.h"

namespace remote_ultra::secure_attention {
  namespace {
    constexpr auto POLICY_KEY = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";
    constexpr auto POLICY = L"SoftwareSASGeneration";
    constexpr auto OUR_KEY = L"SOFTWARE\\" REMOTE_ULTRA_SERVICE_NAME;
    constexpr auto WRITTEN = L"WroteSoftwareSASGeneration";  // set while the policy is ours

    HANDLE service_event = nullptr;  // null when our service did not start this process

    /**
     * @brief Read a number from the registry.
     *
     * @return The number, nothing when it does not exist, or 0, which allows nobody, when it can't be read.
     */
    std::optional<std::uint32_t> read(const wchar_t *key, const wchar_t *name) {
      DWORD value = 0;
      DWORD size = sizeof(value);
      const auto status = RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
      if (status == ERROR_FILE_NOT_FOUND) {
        return std::nullopt;
      }
      return status == ERROR_SUCCESS ? value : 0;
    }

    bool write(const wchar_t *key, const wchar_t *name, DWORD value) {
      const auto status = RegSetKeyValueW(HKEY_LOCAL_MACHINE, key, name, REG_DWORD, &value, sizeof(value));
      if (status != ERROR_SUCCESS) {
        BOOST_LOG(error) << "Couldn't change the Windows policy for Ctrl+Alt+Del: " << status;
      }
      return status == ERROR_SUCCESS;
    }

    bool remove(const wchar_t *key, const wchar_t *name) {
      const auto status = RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, key, name);
      if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) {
        BOOST_LOG(error) << "Couldn't restore the Windows policy for Ctrl+Alt+Del: " << status;
        return false;
      }
      return true;
    }
  }  // namespace

  void apply_policy(bool wanted) {
    const auto policy = read(POLICY_KEY, POLICY);
    switch (decide(wanted, policy, read(OUR_KEY, WRITTEN) == 1)) {
      using enum policy_action_e;
      case write:
        // The note first: without it the value would stay for ever.
        if (secure_attention::write(OUR_KEY, WRITTEN, 1) && secure_attention::write(POLICY_KEY, POLICY, SERVICES_AND_EASE_OF_ACCESS)) {
          BOOST_LOG(info) << "Changed the Windows policy SoftwareSASGeneration, so that services and Ease of Access programs can press Ctrl+Alt+Del";
        }
        break;
      case remove:
        if (secure_attention::remove(POLICY_KEY, POLICY)) {
          secure_attention::remove(OUR_KEY, WRITTEN);
          BOOST_LOG(info) << "Restored the Windows policy SoftwareSASGeneration";
        }
        break;
      case forget:
        secure_attention::remove(OUR_KEY, WRITTEN);
        break;
      case keep:
        break;
    }
    if (wanted && policy && !allows_services(policy)) {
      BOOST_LOG(warning) << "Clients can't send Ctrl+Alt+Del: a policy of this computer or its domain forbids it to services (\"Disable or enable software Secure Attention Sequence\")";
    }
  }

  void start() {
    std::array<wchar_t, 16> text {};
    if (const auto length = GetEnvironmentVariableW(EVENT_VARIABLE, text.data(), text.size()); length > 0 && length < text.size()) {
      const auto event = ULongToHandle(std::wcstoul(text.data(), nullptr, 10));
      // Not for the programs that the host starts.
      if (SetHandleInformation(event, HANDLE_FLAG_INHERIT, 0)) {
        service_event = event;
      }
      SetEnvironmentVariableW(EVENT_VARIABLE, nullptr);
    }

    const bool wanted = config::input.ctrl_alt_del && config::input.keyboard;
    if (wanted && !service_event) {
      BOOST_LOG(warning) << "Clients can't send Ctrl+Alt+Del: the host was not started by its service";
      return;
    }
    apply_policy(wanted);
  }

  bool is_available() {
    return service_event && config::input.ctrl_alt_del && config::input.keyboard && allows_services(read(POLICY_KEY, POLICY));
  }

  bool press() {
    return SetEvent(service_event);
  }
}  // namespace remote_ultra::secure_attention
