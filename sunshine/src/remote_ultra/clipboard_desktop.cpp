/**
 * @file src/remote_ultra/clipboard_desktop.cpp
 * @brief Access to the clipboard of the desktop the host runs on.
 */
// local includes
#include "clipboard_desktop.h"

#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  // standard includes
  #include <algorithm>
  #include <array>
  #include <atomic>
  #include <chrono>
  #include <future>
  #include <utility>

  // lib includes
  #include <QBuffer>
  #include <QClipboard>
  #include <QColorSpace>
  #include <QGuiApplication>
  #include <QImage>
  #include <QMimeData>
  #include <QThreadPool>
  #include <QTimer>
  #include <QUrl>

  #ifdef _WIN32
    // platform includes
    #include <Windows.h>
    // Windows.h must come first
    #include <ole2.h>
  #elif !defined(__APPLE__)
    // local includes
    #include "linux/clipboard_portal.h"
    #include "linux/clipboard_wayland.h"
    #include "src/logging.h"
  #endif

namespace remote_ultra::clipboard {
  namespace {
    std::atomic<unsigned> generation;  ///< Counts the changes of the clipboard, by us or others.

    /**
     * @brief Create a worker that runs one job at a time, in order.
     *
     * @return Pool that is never destroyed, so that a job in progress cannot block the exit of the process.
     */
    QThreadPool *make_worker() {
      auto *pool = new QThreadPool;  // NOSONAR(cpp:S5025): intentionally leaked
      pool->setMaxThreadCount(1);
      return pool;
    }

    /**
     * @brief Check whether the owner of the clipboard asked for its content not to be shared.
     *
     * @return True when the content must not leave this machine.
     */
    bool is_sensitive() {
  #ifdef _WIN32
      static const auto excluded = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
      static const auto ignored = RegisterClipboardFormatW(L"Clipboard Viewer Ignore");
      if (IsClipboardFormatAvailable(excluded) || IsClipboardFormatAvailable(ignored)) {
        return true;
      }
      static const std::array permissions {
        RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"),
        RegisterClipboardFormatW(L"CanUploadToCloudClipboard"),
      };
      // Sensitive unless every value that is present can be read and allows it.
      return std::ranges::any_of(permissions, [](const UINT format) {
        if (!IsClipboardFormatAvailable(format)) {
          return false;
        }
        bool allowed = false;
        if (OpenClipboard(nullptr)) {
          if (const auto handle = GetClipboardData(format); handle && GlobalSize(handle) >= sizeof(DWORD)) {
            if (const auto *value = static_cast<const DWORD *>(GlobalLock(handle))) {
              allowed = *value != 0;
              GlobalUnlock(handle);
            }
          }
          CloseClipboard();
        }
        return !allowed;
      });
  #elif defined(__APPLE__)
      return pasteboard_is_sensitive();
  #else
      return false;  // capture() checks the hint, which is an ordinary format here.
  #endif
    }

    /**
     * @brief Read the clipboard and hand its item over from a worker. Runs on the Qt thread.
     *
     * @param on_change Receives the item.
     */
    void read(const std::function<void(content_t)> &on_change) {
      static auto *const worker = make_worker();
      const auto current = ++generation;
      if (is_sensitive()) {
        return;
      }
      const auto *const mime = QGuiApplication::clipboard()->mimeData();
      auto encode = mime ? capture(*mime) : nullptr;
      // Checked again: the clipboard may have changed while it was being read.
      if (!encode || is_sensitive()) {
        return;
      }
      // On X11 the formats and the content are separate requests, so the content may be the password of an app that
      // copied after the formats were checked. The notice of that is already waiting, and comes before a timer.
      auto *const timer = new QTimer(QCoreApplication::instance());
      timer->setSingleShot(true);
      QObject::connect(timer, &QTimer::timeout, timer, [timer, encode = std::move(encode), on_change, current]() {
        timer->deleteLater();
        if (generation != current) {
          return;
        }
        worker->clear();
        worker->start([encode, on_change, current]() {
          // An image can take seconds to encode; it must not replace what was copied or received meanwhile.
          if (auto content = encode(); generation == current) {
            on_change(std::move(content));
          }
        });
      });
      timer->start(0);
    }
  }  // namespace

  std::function<content_t()> capture(const QMimeData &mime) {
    if (mime.hasFormat(marker)) {
      return nullptr;
    }
    // What cannot be read here could be a password or a file.
    if (mime.hasFormat(password_hint)) {
      if (const auto hint = mime.data(password_hint); hint.isEmpty() || hint == "secret") {
        return nullptr;
      }
    }
    const auto urls = mime.urls();
    if ((urls.isEmpty() && mime.hasFormat("text/uri-list")) || std::ranges::any_of(urls, &QUrl::isLocalFile)) {
      return nullptr;
    }

    // Not hasText(), which is also true for links.
    if (const auto text = mime.hasFormat("text/plain") ? mime.text() : QString {}; !text.isEmpty()) {
      if (std::cmp_greater(text.size(), max_body_size)) {
        return nullptr;
      }
      return [text]() {
        return content_t {text_type, text.toUtf8().toStdString()};
      };
    }

    const auto image = qvariant_cast<QImage>(mime.imageData());
    if (image.isNull() || static_cast<std::uint64_t>(image.width()) * image.height() > max_pixels) {
      return nullptr;
    }
    return [image]() {
      QBuffer png;
      image.save(&png, "PNG");
      return content_t {png_type, png.data().toStdString()};
    };
  }

  std::unique_ptr<QMimeData> compose(const content_t &content) {
    auto mime = std::make_unique<QMimeData>();
    if (content.type == text_type) {
      mime->setText(QString::fromStdString(content.body));
    } else {
      // The format is fixed so that no other image decoder ever sees remote data.
      auto image = QImage::fromData(QByteArray::fromStdString(content.body), "PNG");
      if (image.isNull()) {
        return nullptr;
      }
      // Only the pixels: Qt would hand the color profile over as it came, to be parsed by the app that pastes.
      image = image.convertToFormat(image.hasAlphaChannel() ? QImage::Format_ARGB32 : QImage::Format_RGB32);
      if (image.colorSpace().isValid()) {
        image.convertToColorSpace(QColorSpace::SRgb);
      }
      const auto pixels = QImage(image.constBits(), image.width(), image.height(), image.bytesPerLine(), image.format()).copy();
      if (pixels.isNull()) {
        return nullptr;
      }
      mime->setImageData(pixels);
    }
    mime->setData(marker, "1");
    return mime;
  }

  bool desktop_start(std::function<void(content_t)> on_change, std::function<bool()> is_active) {
  #if !defined(_WIN32) && !defined(__APPLE__)
    // First: Qt may run under Xwayland, which only sees this clipboard at times.
    switch (wayland::start(on_change, is_active)) {
      using enum wayland::session_e;
      case shared:
        return true;
      case unsupported:
        return portal::start(std::move(on_change), std::move(is_active));
      case unresponsive:
        // Once: clients keep asking.
        if (static bool is_logged = false; !std::exchange(is_logged, true)) {
          BOOST_LOG(warning) << "The clipboard is not shared: the Wayland session does not answer";
        }
        return false;
      case none:
        break;
    }
  #endif
    static std::shared_future<bool> started;  // Only the web server's thread gets here.
    if (!started.valid()) {
      auto *const app = QCoreApplication::instance();
      if (!app) {
        return false;
      }

      auto result = std::make_shared<std::promise<bool>>();
      started = result->get_future().share();
      QMetaObject::invokeMethod(
        app,
        [app, result, on_change = std::move(on_change), is_active = std::move(is_active)]() {
  #if !defined(_WIN32) && !defined(__APPLE__)
          if (QGuiApplication::platformName() != "xcb") {
            BOOST_LOG(warning) << "The clipboard is not shared: no X11 or Wayland session";
            result->set_value(false);
            return;
          }
  #endif
  #ifdef __APPLE__
          // Qt only notices changes made by other apps when ours is activated.
          auto *const timer = new QTimer(app);
          QObject::connect(timer, &QTimer::timeout, app, [on_change, is_active, last = pasteboard_change_count()]() mutable {
            const auto count = pasteboard_change_count();
            if (std::exchange(last, count) != count && is_active()) {
              read(on_change);
            }
          });
          timer->start(500);
  #else
          QObject::connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, app, [on_change, is_active]() {
            if (is_active()) {
              read(on_change);
            }
          });
  #endif
          result->set_value(true);
        },
        Qt::QueuedConnection
      );
      // Without a tray the application exists but never runs its events: wait once, not on every request.
      started.wait_for(std::chrono::seconds {1});
    }
    return started.wait_for(std::chrono::seconds {0}) == std::future_status::ready && started.get();
  }

  bool desktop_write(content_t content) {
  #if !defined(_WIN32) && !defined(__APPLE__)
    if (wayland::write(content) || portal::write(content)) {
      return true;
    }
  #endif
    // Without a tray there is no Qt application, and a lost Wayland session leads here.
    if (!QCoreApplication::instance()) {
      return false;
    }
    static auto *const worker = make_worker();
    ++generation;
    worker->clear();
    worker->start([content = std::move(content)]() {
      auto mime = compose(content);
      if (!mime) {
        return;
      }
      auto *const app = QCoreApplication::instance();
      if (!app) {
        return;
      }
      mime->moveToThread(app->thread());
      // Blocking, so that at most one decoded image is waiting for the clipboard.
      QMetaObject::invokeMethod(
        app,
        [mime = mime.release()]() {
          QGuiApplication::clipboard()->setMimeData(mime);
  #ifdef _WIN32
          // Hand the data to the system, so that no other app calls back into this process for it.
          OleFlushClipboard();
  #endif
        },
        Qt::BlockingQueuedConnection
      );
    });
    return true;
  }
}  // namespace remote_ultra::clipboard

#else

namespace remote_ultra::clipboard {
  bool desktop_start(std::function<void(content_t)>, std::function<bool()>) {
    return false;
  }

  bool desktop_write(content_t) {
    return false;
  }
}  // namespace remote_ultra::clipboard

#endif
