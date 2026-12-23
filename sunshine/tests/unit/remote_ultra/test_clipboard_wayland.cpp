/**
 * @file tests/unit/remote_ultra/test_clipboard_wayland.cpp
 * @brief Test src/remote_ultra/linux/clipboard_wayland.cpp.
 */
// test includes
#include "../../tests_common.h"

#if defined SUNSHINE_BUILD_WAYLAND && defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  // standard includes
  #include <chrono>
  #include <condition_variable>
  #include <cstdio>
  #include <cstdlib>
  #include <deque>
  #include <map>
  #include <mutex>

  // lib includes
  #include <QBuffer>
  #include <QImage>

  // local includes
  #include <src/remote_ultra/clipboard_desktop.h>
  #include <src/remote_ultra/linux/clipboard_wayland.h>

using namespace remote_ultra::clipboard;
using namespace std::literals;

namespace {
  /**
   * @brief Read an offer held in memory.
   *
   * @param offer Data of each format; nothing stands for a format that cannot be read.
   * @param fetched Receives the names of the formats that were read.
   * @return What would be shared.
   */
  std::optional<content_t> read(const std::map<std::string, std::optional<std::string>> &offer, std::vector<std::string> *fetched = nullptr) {
    std::vector<std::string> formats;
    for (const auto &[format, _] : offer) {
      formats.push_back(format);
    }
    return wayland::read_offer(formats, [&](const std::string &format, const std::size_t limit) -> std::optional<std::string> {
      if (fetched) {
        fetched->push_back(format);
      }
      const auto &data = offer.at(format);
      return data && data->size() <= limit ? data : std::nullopt;
    });
  }
}  // namespace

TEST(ClipboardWaylandTest, TextWinsOverImage) {
  const auto item = read({{"text/plain;charset=utf-8", "h\u00e9llo"}, {png_type, "png"}});
  ASSERT_TRUE(item);
  EXPECT_EQ(item->type, text_type);
  EXPECT_EQ(item->body, "h\u00e9llo");
}

TEST(ClipboardWaylandTest, ImageIsReadAsIs) {
  const auto item = read({{png_type, "png"}, {"image/bmp", "bmp"}});
  ASSERT_TRUE(item);
  EXPECT_EQ(item->type, png_type);
  EXPECT_EQ(item->body, "png");
}

TEST(ClipboardWaylandTest, OurOwnItemIsNotRead) {
  std::vector<std::string> fetched;
  EXPECT_FALSE(read({{marker, "1"}, {"text/plain", "text"}}, &fetched));
  EXPECT_TRUE(fetched.empty());
}

TEST(ClipboardWaylandTest, PasswordIsNotRead) {
  std::vector<std::string> fetched;
  EXPECT_FALSE(read({{password_hint, "secret"}, {"text/plain", "password"}}, &fetched));
  EXPECT_EQ(fetched, std::vector<std::string> {password_hint});
}

TEST(ClipboardWaylandTest, UnreadableHintCountsAsPassword) {
  EXPECT_FALSE(read({{password_hint, std::nullopt}, {"text/plain", "password"}}));
}

TEST(ClipboardWaylandTest, FilesAreNotRead) {
  EXPECT_FALSE(read({{"text/uri-list", "https://example.com\r\nfile:///tmp/file\r\n"}, {"text/plain", "/tmp/file"}}));
}

TEST(ClipboardWaylandTest, UnreadableUrlsCountAsFiles) {
  EXPECT_FALSE(read({{"text/uri-list", ""}, {"text/plain", "/tmp/file"}}));
}

TEST(ClipboardWaylandTest, OfferWithTooManyFormatsIsNotRead) {
  std::map<std::string, std::optional<std::string>> offer {{"text/plain", "text"}};
  for (int i = 0; i < 256; ++i) {
    offer.emplace("format/" + std::to_string(i), "");
  }
  EXPECT_FALSE(read(offer));
}

TEST(ClipboardWaylandTest, LinkIsReadAsText) {
  const auto item = read({{"text/uri-list", "https://example.com"}, {"text/plain", "https://example.com"}});
  ASSERT_TRUE(item);
  EXPECT_EQ(item->body, "https://example.com");
}

TEST(ClipboardWaylandTest, OversizeTextIsNotRead) {
  EXPECT_FALSE(read({{"text/plain", std::string(max_body_size + 1, 'a')}}));
}

TEST(ClipboardWaylandTest, HtmlAloneIsNotRead) {
  EXPECT_FALSE(read({{"text/html", "<b>text</b>"}}));
}

// Replaces the clipboard of the session it runs in, so it only runs on request: see kwin-session.sh and gnome-session.sh.
class ClipboardWaylandSessionTest: public testing::Test {
protected:
  void SetUp() override {
    static const bool is_gnome = std::getenv("REMOTE_ULTRA_TEST_GNOME");
    if (!is_gnome && !std::getenv("REMOTE_ULTRA_TEST_KWIN")) {
      GTEST_SKIP() << "Neither REMOTE_ULTRA_TEST_KWIN nor REMOTE_ULTRA_TEST_GNOME is set";
    }
    static const auto is_started = []() {
      run("wl-copy 'copied before'");
      const bool result = desktop_start(
        [](content_t content) {
          {
            const std::scoped_lock lock {mutex};
            items.push_back(std::move(content));
          }
          arrived.notify_one();
        },
        []() {
          return true;
        }
      );
      if (is_gnome) {
        wait_for_portal();
      }
      return result;
    }();
    ASSERT_TRUE(is_started);
  }

  /**
   * @brief Copy until it arrives: the portal shares a moment after the start.
   */
  static void wait_for_portal() {
    for (int attempt = 0; attempt < 30; ++attempt) {
      const auto text = "attempt " + std::to_string(attempt);
      run("wl-copy '" + text + "'");
      std::unique_lock lock {mutex};
      if (arrived.wait_for(lock, 1s, [&text]() {
            return !items.empty() && items.back().body == text;
          })) {
        items.clear();
        return;
      }
    }
    ADD_FAILURE() << "The portal never shared the clipboard";
  }

  static std::string run(const std::string &command) {
    std::string output;
    auto *const pipe = popen(("timeout 10 " + command).c_str(), "r");
    char buffer[4096];
    while (const auto size = fread(buffer, 1, sizeof(buffer), pipe)) {
      output.append(buffer, size);
    }
    EXPECT_EQ(pclose(pipe), 0) << command;
    return output;
  }

  static content_t next() {
    std::unique_lock lock {mutex};
    if (!arrived.wait_for(lock, 10s, []() {
          return !items.empty();
        })) {
      ADD_FAILURE() << "Nothing arrived";
      return {};
    }
    auto item = std::move(items.front());
    items.pop_front();
    return item;
  }

  // The writer has no answer: the first reader that sees it proves that it is there.
  static std::string paste_ours(const std::string &format) {
    for (int attempt = 0; attempt < 100; ++attempt) {
      if (run("wl-paste --list-types").contains(marker)) {
        return run("wl-paste --no-newline --type '" + format + "'");
      }
    }
    return "never written";
  }

  static inline std::mutex mutex;
  static inline std::condition_variable arrived;
  static inline std::deque<content_t> items;
};

TEST_F(ClipboardWaylandSessionTest, TextCopiedAfterTheStartArrives) {
  run("wl-copy 'h\u00e9llo'");
  const auto item = next();
  EXPECT_EQ(item.type, text_type);
  EXPECT_EQ(item.body, "h\u00e9llo");
}

TEST_F(ClipboardWaylandSessionTest, PasswordDoesNotArrive) {
  run("wl-copy --sensitive password");
  run("wl-copy next");
  EXPECT_EQ(next().body, "next");
}

TEST_F(ClipboardWaylandSessionTest, LargeTextArrivesWhole) {
  run("sh -c 'head -c 4000000 /dev/zero | tr \"\\\\0\" a | wl-copy --type text/plain'");
  EXPECT_EQ(next().body, std::string(4000000, 'a'));
}

TEST_F(ClipboardWaylandSessionTest, CopiedImageArrives) {
  QImage image {3, 1, QImage::Format_RGB32};
  image.fill(Qt::blue);
  ASSERT_TRUE(image.save("copied.png"));
  run("wl-copy --type image/png < copied.png");
  const auto item = next();
  EXPECT_EQ(item.type, png_type);
  EXPECT_EQ(QImage::fromData(QByteArray::fromStdString(item.body), "PNG").size(), QSize(3, 1));
}

TEST_F(ClipboardWaylandSessionTest, WrittenTextIsPastedAndDoesNotComeBack) {
  ASSERT_TRUE(desktop_write({text_type, std::string(1000000, 'b')}));
  EXPECT_EQ(paste_ours("text/plain"), std::string(1000000, 'b'));
  run("wl-copy next");
  EXPECT_EQ(next().body, "next");
}

TEST_F(ClipboardWaylandSessionTest, WrittenImageIsPasted) {
  QImage image {2, 1, QImage::Format_RGB32};
  image.fill(Qt::red);
  QBuffer png;
  ASSERT_TRUE(image.save(&png, "PNG"));
  ASSERT_TRUE(desktop_write({png_type, png.data().toStdString()}));
  EXPECT_EQ(QImage::fromData(QByteArray::fromStdString(paste_ours(png_type)), "PNG").size(), QSize(2, 1));
}
#endif
