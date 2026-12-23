/**
 * @file tests/unit/remote_ultra/test_desktop_texts.cpp
 * @brief Tests for src/remote_ultra/desktop_texts.*.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <fstream>
#include <iterator>
#include <regex>
#include <string>
#include <utility>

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
   * @brief Count the placeholders of a text, those of std::format and those of Qt.
   */
  auto placeholders(const std::string &text) {
    return std::pair {text.find("{}") != std::string::npos, text.find("%1") != std::string::npos};
  }

  /**
   * @brief Check that every text that a source file shows has Portuguese.
   *
   * @param file Path in the source tree.
   * @param text Expression whose first group is the literal, as written.
   * @param at_least How many texts it must find.
   */
  void expect_portuguese(const std::string &file, const std::regex &text, const int at_least) {
    std::ifstream in {std::string {SUNSHINE_SOURCE_DIR} + "/" + file};
    const std::string code {std::istreambuf_iterator<char> {in}, {}};
    int found = 0;
    for (std::sregex_iterator match {code.begin(), code.end(), text}, end; match != end; ++match, ++found) {
      auto english = std::regex_replace((*match)[1].str(), std::regex {R"("\s*")"}, "");
      english = std::regex_replace(english, std::regex {R"(\\n)"}, "\n");
      english = std::regex_replace(english, std::regex {R"(\\")"}, "\"");
      const std::string portuguese = translated(english.c_str());
      EXPECT_TRUE(portuguese != english || english == "PIN:") << file << ": " << english;
      EXPECT_EQ(placeholders(portuguese), placeholders(english)) << english;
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

TEST_F(DesktopTextsTest, UnknownTextStays) {
  config::sunshine.locale = "pt_BR";
  EXPECT_STREQ(translated("PayPal"), "PayPal");
}

TEST_F(DesktopTextsTest, EveryTextOfThePairingWindowHasPortuguese) {
  config::sunshine.locale = "pt_BR";
  // A text may go on in the next line, as another literal
  expect_portuguese("src/remote_ultra/pairing_dialog.cpp", std::regex {R"re(\b(?:text|translated)\(\s*"((?:[^"\\]|\\.|"\s*")*)")re"}, 30);
}

TEST_F(DesktopTextsTest, EveryNotificationHasPortuguese) {
  config::sunshine.locale = "pt_BR";
  expect_portuguese("src/system_tray.cpp", std::regex {R"re(\btranslated\("([^"]*)")re"}, 15);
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
