/**
 * @file tests/unit/remote_ultra/test_desktop_texts.cpp
 * @brief Tests for src/remote_ultra/desktop_texts.*.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <algorithm>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>

#if defined(SUNSHINE_TRAY) && SUNSHINE_TRAY >= 1
  // lib includes
  #include <tray.h>
#endif

// local includes
#include "src/config.h"
#include "src/remote_ultra/desktop_texts.h"
#include "src/system_tray.h"

using remote_ultra::desktop_texts::translated;

namespace {
  class DesktopTextsTest: public testing::Test {
  protected:
    void TearDown() override {
      config::sunshine.locale = locale_;
    }

  private:
    std::string locale_ = config::sunshine.locale;
  };

  /**
   * @brief Count what matches an expression.
   */
  auto count(const std::string &text, const std::string &expression) {
    const std::regex regex {expression};
    return std::distance(std::sregex_iterator {text.begin(), text.end(), regex}, {});
  }

  /**
   * @brief Read a file of the source tree.
   */
  std::string source(const std::string &file) {
    std::ifstream in {std::string {SUNSHINE_SOURCE_DIR} + "/" + file};
    return {std::istreambuf_iterator<char> {in}, {}};
  }

  /**
   * @brief Check that every text that a source file shows has Portuguese.
   *
   * @param file Path in the source tree.
   * @param text Expression whose first group is the literal, as written.
   * @param at_least How many texts it must find.
   */
  void expect_portuguese(const std::string &file, const std::regex &text, const int at_least) {
    const auto code = source(file);
    int found = 0;
    for (std::sregex_iterator match {code.begin(), code.end(), text}, end; match != end; ++match, ++found) {
      auto english = std::regex_replace((*match)[1].str(), std::regex {R"("\s*")"}, "");
      english = std::regex_replace(english, std::regex {R"(" PROJECT_NAME ")"}, PROJECT_NAME);
      english = std::regex_replace(english, std::regex {R"(\\n)"}, "\n");
      english = std::regex_replace(english, std::regex {R"(\\")"}, "\"");
      const std::string portuguese = translated(english.c_str());
      EXPECT_NE(portuguese, english) << file;
      EXPECT_EQ(count(portuguese, R"(\{\}|%1)"), count(english, R"(\{\}|%1)")) << english;
    }
    EXPECT_GE(found, at_least) << file;
  }
}  // namespace

TEST_F(DesktopTextsTest, OtherLanguagesGetEnglish) {
  config::sunshine.locale = "de";
  EXPECT_STREQ(translated("Quit"), "Quit");
}

TEST_F(DesktopTextsTest, PortugueseIsChosenByTheSettings) {
  config::sunshine.locale = "pt_BR";
  EXPECT_STREQ(translated("Quit"), "Sair");
}

TEST_F(DesktopTextsTest, NoTextOfTheTrayOrThePairingWindowNamesUpstream) {
  const std::regex text {R"re((?:\b(?:text|translated)\(|\.text = |(?:notification_title|notification_text) = )\s*"((?:[^"\\]|\\.)*)")re"};
  for (const auto *const locale : {"en", "de", "pt_BR"}) {
    config::sunshine.locale = locale;
    for (const auto *const file : {"src/system_tray.cpp", "src/remote_ultra/pairing_dialog.cpp"}) {
      const auto code = source(file);
      int found = 0;
      for (std::sregex_iterator match {code.begin(), code.end(), text}, end; match != end; ++match, ++found) {
        const std::string shown = translated((*match)[1].str().c_str());
        EXPECT_FALSE(shown.contains("Sunshine")) << file << ": " << shown;
      }
      EXPECT_GE(found, 15) << file;
    }
  }
}

TEST_F(DesktopTextsTest, UnknownTextStays) {
  config::sunshine.locale = "pt_BR";
  EXPECT_STREQ(translated("PayPal"), "PayPal");
}

TEST_F(DesktopTextsTest, EveryTextOfThePairingWindowHasPortuguese) {
  config::sunshine.locale = "pt_BR";
  // A text may go on in the next line, as another literal
  expect_portuguese("src/remote_ultra/pairing_dialog.cpp", std::regex {R"re(\b(?:text|translated)\(\s*"((?:[^"\\]|\\.|"\s*(?:PROJECT_NAME\s*)?")*)")re"}, 30);
  // Object names are in lower case, and PIN is PIN
  EXPECT_EQ(count(source("src/remote_ultra/pairing_dialog.cpp"), R"re(QStringLiteral\("(?:[A-Z][a-z ]|%))re"), 0);
}

TEST_F(DesktopTextsTest, EveryWarningAtTheStartHasPortuguese) {
  config::sunshine.locale = "pt_BR";
  const std::regex text {R"re((?:\bconstexpr auto \w+ =|#define REASON) "((?:[^"\\]|\\.|" PROJECT_NAME ")*)";?\n)re"};
  expect_portuguese("src/remote_ultra/windows/stock.cpp", text, 2);
  expect_portuguese("src/remote_ultra/macos/stock.mm", text, 1);
}

TEST_F(DesktopTextsTest, EveryNotificationHasPortuguese) {
  config::sunshine.locale = "pt_BR";
  expect_portuguese("src/system_tray.cpp", std::regex {R"re(\btranslated\("([^"]*)")re"}, 15);
  // Without the parts that are in no build
  auto code = source("src/system_tray.cpp");
  for (auto start = code.find("\n  #if 0"); start != std::string::npos; start = code.find("\n  #if 0")) {
    code.erase(start, std::min(code.find("\n  #endif", start), code.find("\n  #else", start)) - start);
  }
  code = std::regex_replace(code, std::regex {R"re(translated\("[^"]*"\))re"}, "");
  EXPECT_EQ(count(code, R"re((?:notification_title|notification_text|message|msg) \+?= [^;"]*"[A-Z])re"), 0);
}

#if defined(SUNSHINE_TRAY) && SUNSHINE_TRAY >= 1
TEST_F(DesktopTextsTest, EveryItemOfTheTrayMenuHasPortuguese) {
  config::sunshine.locale = "pt_BR";
  for (const auto *item = system_tray::tray_data_for_testing().menu; item->text != nullptr; ++item) {
    if (const std::string label = item->text; label != "-") {
      EXPECT_NE(translated(label.c_str()), label);
    }
  }
}
#endif
