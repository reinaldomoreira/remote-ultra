/**
 * @file src/remote_ultra/macos/virtual_display_macos.mm
 * @brief Virtual monitors on macOS.
 */
// standard includes
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

// platform includes
#include <Block.h>
#include <dlfcn.h>

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <QuartzCore/QuartzCore.h>

// local includes
#include "src/logging.h"
#include "src/remote_ultra/macos/host_hooks.h"
#include "src/remote_ultra/macos/virtual_display_macos.h"

using namespace std::literals;

namespace remote_ultra::virtual_display {
  namespace vdd = ::virtual_display::driver;

  namespace {
    /**
     * @brief Black windows over some displays. Not for the main thread, which has to be free to make them.
     */
    class cover_t {
    public:
      explicit cover_t(const std::set<std::uint32_t> &display_ids) {
        // A mirror has no screen of its own: it shows the one it mirrors.
        std::set<std::uint32_t> shown;
        for (const auto id : display_ids) {
          const auto source = CGDisplayMirrorsDisplay(id);
          shown.insert(source == kCGNullDirectDisplay ? id : source);
        }

        // The block can still run after the wait below gave up, so it owns what it uses.
        NSMutableArray<NSWindow *> *windows = windows_;
        const auto done = dispatch_semaphore_create(0);
        dispatch_async(dispatch_get_main_queue(), ^{
          [NSApplication sharedApplication];
          for (NSScreen *screen in [NSScreen screens]) {
            if (!shown.contains([screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue])) {
              continue;
            }
            NSWindow *window = [[NSWindow alloc] initWithContentRect:screen.frame styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
            window.releasedWhenClosed = NO;
            window.backgroundColor = [NSColor blackColor];
            window.level = CGShieldingWindowLevel();
            window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorFullScreenAuxiliary;
            [window orderFrontRegardless];
            [window display];
            [windows addObject:window];
            [window release];
          }
          // Now, not when this thread gets to it: the caller uncovers the displays next.
          [CATransaction flush];
          dispatch_semaphore_signal(done);
        });
        complete_ = dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0 && windows.count == shown.size();
        dispatch_release(done);
      }

      ~cover_t() {
        NSMutableArray<NSWindow *> *windows = windows_;
        dispatch_async(dispatch_get_main_queue(), ^{
          for (NSWindow *window in windows) {
            [window close];
          }
          // Here, because windows must not end on another thread.
          [windows removeAllObjects];
        });
        [windows_ release];
      }

      cover_t(const cover_t &) = delete;
      cover_t &operator=(const cover_t &) = delete;

      bool complete() const {
        return complete_;
      }

    private:
      NSMutableArray<NSWindow *> *windows_ = [[NSMutableArray alloc] init];
      bool complete_ = false;
    };

    class core_graphics_desktop_t: public desktop_t {
    public:
      std::optional<std::vector<std::uint32_t>> displays() override {
        auto ids = online();
        if (ids) {
          // A Mac without any monitor still lists a display: one of this vendor number, or the window server's own
          // placeholder. The vendor 'unkn' alone could be a real monitor that doesn't say who made it.
          std::erase_if(*ids, [](const CGDirectDisplayID id) {
            const auto vendor = CGDisplayVendorNumber(id);
            return vendor == 0xFFFFFFFF || (vendor == 'unkn' && CGDisplayModelNumber(id) == 'virt');
          });
        }
        return ids;
      }

      bool make_primary(const std::uint32_t display_id) override {
        if (CGMainDisplayID() == display_id) {
          return true;
        }
        const auto ids = online();
        CGDisplayConfigRef config = nullptr;
        if (!ids || CGBeginDisplayConfiguration(&config) != kCGErrorSuccess) {
          return false;
        }

        // The primary display is the one at (0, 0), so move the whole arrangement.
        const auto origin = CGDisplayBounds(display_id).origin;
        for (const auto id : *ids) {
          // Moving the mirror of another display would end the mirroring.
          if (CGDisplayMirrorsDisplay(id) != kCGNullDirectDisplay) {
            continue;
          }
          const auto old = CGDisplayBounds(id).origin;
          if (CGConfigureDisplayOrigin(config, id, static_cast<std::int32_t>(old.x - origin.x), static_cast<std::int32_t>(old.y - origin.y)) != kCGErrorSuccess) {
            CGCancelDisplayConfiguration(config);
            return false;
          }
        }
        return CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly) == kCGErrorSuccess;
      }

      bool capture(const std::uint32_t display_id) override {
        return CGDisplayCapture(display_id) == kCGErrorSuccess;
      }

      bool release(const std::uint32_t display_id) override {
        // The call waits for display changes under way, such as the removal of our own monitor. Outside the main thread,
        // which takes the same notices, it can miss their end and then only returns after 10 seconds. Like cover_t, this
        // is not for the main thread itself.
        const auto taken = std::make_shared<std::atomic_flag>();
        __block bool released = false;
        const auto block = dispatch_block_create(static_cast<dispatch_block_flags_t>(0), ^{
          if (!taken->test_and_set()) {
            released = CGDisplayRelease(display_id) == kCGErrorSuccess;
          }
        });
        dispatch_async(dispatch_get_main_queue(), block);
        if (dispatch_block_wait(block, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) != 0) {
          if (taken->test_and_set()) {
            dispatch_block_wait(block, DISPATCH_TIME_FOREVER);
          } else {
            // The block does nothing now: later it could light up a screen captured again.
            BOOST_LOG(warning) << "The main thread is busy; turning on display "sv << display_id << " without it"sv;
            released = CGDisplayRelease(display_id) == kCGErrorSuccess;
          }
        }
        Block_release(block);
        return released;
      }

      std::shared_ptr<void> cover(const std::set<std::uint32_t> &display_ids) override {
        auto cover = std::make_shared<cover_t>(display_ids);
        if (!cover->complete()) {
          return nullptr;
        }
        // Until the window server drew them.
        pause();
        return cover;
      }

      bool request_lock() override {
        // Private; macOS has no public call to lock the screen.
        static const auto lock_screen = []() {
          void *library = dlopen("/System/Library/PrivateFrameworks/login.framework/Versions/Current/login", RTLD_LAZY);
          return library ? reinterpret_cast<int (*)()>(dlsym(library, "SACLockScreenImmediate")) : nullptr;
        }();
        if (!lock_screen) {
          return false;
        }
        lock_screen();
        return true;
      }

      void pause() override {
        std::this_thread::sleep_for(100ms);
      }

    private:
      static std::optional<std::vector<std::uint32_t>> online() {
        std::vector<std::uint32_t> ids(32);
        std::uint32_t count = 0;
        if (CGGetOnlineDisplayList(static_cast<std::uint32_t>(ids.size()), ids.data(), &count) != kCGErrorSuccess) {
          return std::nullopt;
        }
        ids.resize(count);
        return ids;
      }
    };

    /**
     * @brief The library's object for one identity, kept because it waits for its previous monitor to be gone.
     */
    struct slot_t {
      std::unique_ptr<vdd::MacVirtualDisplay> display;
      vdd::MacDisplayRequest request {};  ///< What the last monitor was created with.
      std::uint32_t os_display_id = kCGNullDirectDisplay;  ///< The last monitor, which may be gone.
    };

    struct slots_t {
      std::atomic_bool &pending;
      std::mutex mutex;  ///< Guards the map against the library's report threads.
      std::map<std::uint64_t, slot_t> by_id;

      void update_removal_pending() {
        std::scoped_lock lock {mutex};
        pending = std::ranges::any_of(by_id, [](const auto &entry) {
          return entry.second.display->is_removal_pending();
        });
      }
    };

    class mac_monitor_t: public monitor_t {
    public:
      mac_monitor_t(slots_t &slots, desktop_t &desktop, slot_t &slot):
          slots_ {slots},
          desktop_ {desktop},
          display_ {*slot.display},
          os_display_id_ {slot.os_display_id} {
      }

      ~mac_monitor_t() override {
        display_.remove_temporary_display();
        slots_.update_removal_pending();
      }

      std::string selector() const override {
        return std::to_string(os_display_id_);
      }

      void make_primary() override {
        if (!desktop_.make_primary(os_display_id_)) {
          BOOST_LOG(warning) << "Couldn't make the virtual monitor the primary one; apps may open on another"sv;
        }
      }

    private:
      slots_t &slots_;
      desktop_t &desktop_;
      vdd::MacVirtualDisplay &display_;
      std::uint32_t os_display_id_;
    };

    std::string error_text(const vdd::MacDisplayResult &result) {
      switch (result.status) {
        case vdd::MacDisplayStatus::SessionLocked:
          return "the Mac is locked. Unlock it and try again.";
        case vdd::MacDisplayStatus::DisplaysAsleep:
          return "the Mac's displays are asleep. Wake it and try again.";
        case vdd::MacDisplayStatus::Settling:
          return "the previous monitor is still being removed. Try again in a few seconds.";
        default:
          return result.detail;
      }
    }

    class mac_backend_t: public backend_t {
    public:
      mac_backend_t(std::shared_ptr<vdd::MacDisplaySystem> system, std::unique_ptr<desktop_t> desktop, std::atomic_bool &pending):
          system_ {std::move(system)},
          desktop_ {std::move(desktop)},
          slots_ {new slots_t {.pending = pending}} {
      }

      ~mac_backend_t() override {
        release_captured();

        std::vector<std::unique_ptr<vdd::MacVirtualDisplay>> removable;
        {
          std::scoped_lock lock {slots_->mutex};
          std::erase_if(slots_->by_id, [&removable](auto &entry) {
            if (entry.second.display->is_removal_pending()) {
              return false;
            }
            removable.push_back(std::move(entry.second.display));
            return true;
          });
        }
        // Outside the lock: it waits for the reports, which take it.
        removable.clear();
        if (!slots_->by_id.empty()) {
          // Destroying these would remove their monitors now, which isn't safe; they go away with the process.
          static_cast<void>(slots_.release());
        }
      }

      std::expected<std::unique_ptr<monitor_t>, std::string> create(const request_t &request) override {
        auto wanted = to_library_request(request);
        auto &slot = slot_for(wanted.display_id);
        const bool kept = slot.display->is_removal_pending();

        auto result = slot.display->create_temporary_display(wanted);
        if (result.status == vdd::MacDisplayStatus::DisplaysAsleep && !slots_->pending && system_->wake_displays()) {
          wait_until([this]() {
            return !system_->are_displays_asleep();
          });
          result = slot.display->create_temporary_display(wanted);
        }
        if (kept && (result.status == vdd::MacDisplayStatus::SessionLocked || result.status == vdd::MacDisplayStatus::DisplaysAsleep || result.status == vdd::MacDisplayStatus::Settling)) {
          // The old mode is better than nothing: the user can connect and unlock the Mac.
          if (auto old = slot.display->create_temporary_display(slot.request); old.ok()) {
            BOOST_LOG(warning) << "The virtual monitor keeps its previous mode: "sv << error_text(result);
            wanted = slot.request;
            result = std::move(old);
          }
        }
        slots_->update_removal_pending();
        if (!result.ok()) {
          return std::unexpected {error_text(result)};
        }

        slot.request = std::move(wanted);
        slot.os_display_id = result.os_display_id;
        if (request.primary && !desktop_->make_primary(slot.os_display_id)) {
          BOOST_LOG(warning) << "Couldn't make the virtual monitor the primary one; apps may open on another"sv;
        }
        return std::make_unique<mac_monitor_t>(*slots_, *desktop_, slot);
      }

      bool has_physical_display() override {
        const auto ids = physical_displays();
        // Unknown counts as present: nobody asked for a virtual monitor in its place.
        return !ids || !ids->empty();
      }

      bool set_physical_dark(const bool dark) override {
        if (!dark) {
          return release_captured();
        }

        const auto ids = physical_displays();
        if (!ids) {
          return false;
        }
        // One that was unplugged comes back uncaptured.
        std::erase_if(captured_, [&ids](const std::uint32_t id) {
          return std::ranges::find(*ids, id) == ids->end();
        });
        for (const auto id : *ids) {
          if (captured_.contains(id)) {
            continue;
          }
          if (!desktop_->capture(id)) {
            BOOST_LOG(error) << "Couldn't turn off display "sv << id;
            return false;
          }
          captured_.insert(id);
        }
        return true;
      }

      bool lock_host() override {
        if (system_->is_session_locked()) {
          return true;
        }
        // macOS ignores the request while a display is captured, so something else has to hide the desktop meanwhile.
        const bool dark = !captured_.empty();
        const auto cover = dark ? desktop_->cover(captured_) : nullptr;
        // The caller removes monitors next, which is only held back once macOS reports the lock.
        const bool locked = (!dark || (cover && release_captured())) && desktop_->request_lock() && wait_until([this]() {
                              return system_->is_session_locked();
                            });
        if (dark && !locked) {
          set_physical_dark(true);
        }
        if (dark && locked) {
          // macOS reports the lock a second or more before its lock screen hides the desktop. That one shows over the cover.
          for (int checks = 0; checks < 30; ++checks) {
            desktop_->pause();
          }
        }
        return locked;
      }

      bool recover(const std::function<void()> &) override {
        // Virtual monitors and captured displays end with the process that made them, so after a crash the
        // screens are already on and nothing tells that it happened: the Mac isn't locked.
        return false;
      }

    private:
      slot_t &slot_for(const std::uint64_t id) {
        std::scoped_lock lock {slots_->mutex};
        auto &slot = slots_->by_id[id];
        if (!slot.display) {
          const auto report = [slots = slots_.get()](const std::string &line) {
            BOOST_LOG(info) << line;
            // The only notice of a postponed removal that went ahead.
            slots->update_removal_pending();
          };
          slot.display = std::make_unique<vdd::MacVirtualDisplay>(system_, vdd::MacVirtualDisplayOptions {.diagnostics = report});
        }
        return slot;
      }

      std::optional<std::vector<std::uint32_t>> physical_displays() {
        auto ids = desktop_->displays();
        if (ids) {
          std::erase_if(*ids, [this](const std::uint32_t id) {
            return std::ranges::any_of(slots_->by_id, [id](const auto &entry) {
              return entry.second.os_display_id == id;
            });
          });
        }
        return ids;
      }

      bool release_captured() {
        const auto online = desktop_->displays();
        std::erase_if(captured_, [this, &online](const std::uint32_t id) {
          return desktop_->release(id) || (online && std::ranges::find(*online, id) == online->end());
        });
        return captured_.empty();
      }

      template<class Condition>
      bool wait_until(Condition condition) {
        for (int checks = 0; checks < 50; ++checks) {
          if (condition()) {
            return true;
          }
          desktop_->pause();
        }
        return condition();
      }

      std::shared_ptr<vdd::MacDisplaySystem> system_;
      std::unique_ptr<desktop_t> desktop_;
      std::unique_ptr<slots_t> slots_;
      std::set<std::uint32_t> captured_;
    };
  }  // namespace

  vdd::MacDisplayRequest to_library_request(const request_t &request) {
    return {
      .display_id = std::max<std::uint64_t>(request.id, 1),
      .width = static_cast<std::uint32_t>(std::max(request.width, 0)),
      .height = static_cast<std::uint32_t>(std::max(request.height, 0)),
      .refresh_rate_millihz = std::clamp(static_cast<std::uint32_t>(std::max(request.refresh_mhz, 0)), vdd::kMacMinRefreshRateMilliHz, vdd::kMacMaxRefreshRateMilliHz),
    };
  }

  std::unique_ptr<backend_t> make_backend(std::shared_ptr<vdd::MacDisplaySystem> system, std::unique_ptr<desktop_t> desktop, std::atomic_bool &pending) {
    if (!system->is_available()) {
      return nullptr;
    }
    return std::make_unique<mac_backend_t>(std::move(system), std::move(desktop), pending);
  }

  std::unique_ptr<backend_t> make_backend() {
    return make_backend(vdd::make_macos_display_system(), std::make_unique<core_graphics_desktop_t>(), removal_pending);
  }
}  // namespace remote_ultra::virtual_display
