/**
 * @file tests/unit/remote_ultra/test_pairing_dialog.cpp
 * @brief Test src/remote_ultra/pairing_dialog.cpp
 */
// test includes
#include "../../tests_common.h"

#if defined(SUNSHINE_TRAY) && SUNSHINE_TRAY >= 1

  // standard includes
  #include <algorithm>
  #include <chrono>
  #include <cstdio>
  #include <cstdlib>
  #include <functional>

  // local includes
  #include <src/remote_ultra/pairing_dialog.h>

  // lib includes, after the others because Qt defines macros such as `emit` and `slots`
  #include <QApplication>
  #include <QDialog>
  #include <QLabel>
  #include <QLineEdit>
  #include <QPushButton>
  #include <QTimer>
  #include <QTreeWidget>

using namespace remote_ultra::pairing;

namespace {
  /**
   * @brief Add a pairing request.
   *
   * @param unique_id Identifier sent by the client.
   * @param name Device name sent by the client.
   * @return Approval identifier of the request.
   */
  std::string add_request(const std::string &unique_id, const std::string &name = "Laptop") {
    nvhttp::pair_session_t session;
    session.client.uniqueID = unique_id;
    session.async_insert_pin.salt = "ff5dc6eda99339a8a0793e216c4257c4";
    session.async_insert_pin.device_name = name;
    session.async_insert_pin.address = "192.0.2.30";
    std::string id;
    EXPECT_EQ(nvhttp::insert_pair_session(std::move(session), id), nvhttp::pair_session_insert_e::ADDED);
    return id;
  }

  /**
   * @brief The visible pairing window and its controls.
   */
  struct window_t {
    std::unique_ptr<QDialog> dialog = make_dialog();
    QTreeWidget *requests = dialog->findChild<QTreeWidget *>("requests");
    QLineEdit *pin = dialog->findChild<QLineEdit *>("pin");
    QPushButton *pair = dialog->findChild<QPushButton *>("pair");
    QPushButton *reject = dialog->findChild<QPushButton *>("reject");
    QLabel *status = dialog->findChild<QLabel *>("status");
    QTimer *timer = dialog->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);

    window_t() {
      dialog->show();
      // Tests refresh by hand, so that no result depends on the clock.
      timer->stop();
    }

    /**
     * @brief Do what the timer does every second.
     */
    void refresh() const {
      QMetaObject::invokeMethod(timer, "timeout");
    }

    /**
     * @brief Select a request as the user would.
     *
     * @param id Approval identifier of the request.
     */
    void choose(const std::string &id) const {
      for (int row = 0; row < requests->topLevelItemCount(); ++row) {
        if (auto *item = requests->topLevelItem(row); item->data(0, Qt::UserRole).toString().toStdString() == id) {
          requests->setCurrentItem(item);
          return;
        }
      }
      ADD_FAILURE() << "No such request on screen";
    }
  };

  /**
   * @brief Run a test body with an offscreen QApplication, then end the process.
   *
   * A process holds a single QApplication and the tray tests need a real one, so this runs in a death test's child.
   *
   * @param body Test body.
   */
  [[noreturn]] void run_offscreen(const std::function<void()> &body) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char name[] = "test_sunshine";
    static char *argv[] = {name, nullptr};
    new QApplication(argc, argv);
    if (QApplication::platformName() != QStringLiteral("offscreen")) {
      std::_Exit(2);
    }
    body();
    std::fflush(nullptr);
    std::_Exit(testing::Test::HasFailure() ? 1 : 0);
  }

  /**
   * @brief Fixture for tests of the window itself.
   */
  class PairingDialogTest: public testing::Test {
  protected:
    void SetUp() override {
      GTEST_FLAG_SET(death_test_style, "threadsafe");
    }

    void TearDown() override {
      GTEST_FLAG_SET(death_test_style, saved_style_);
    }

    static void expect_passes(const std::function<void()> &body) {
      EXPECT_EXIT(run_offscreen(body), testing::ExitedWithCode(0), "");
    }

  private:
    std::string saved_style_ = GTEST_FLAG_GET(death_test_style);
  };

  /**
   * @brief Build a list of requests.
   *
   * @param ids Approval identifiers.
   * @return Requests with those identifiers.
   */
  std::vector<nvhttp::pending_pairing_t> requests_of(const std::initializer_list<const char *> ids) {
    std::vector<nvhttp::pending_pairing_t> requests;
    for (const auto *id : ids) {
      requests.push_back({id, "Laptop", "192.0.2.30"});
    }
    return requests;
  }
}  // namespace

TEST(PairingSelectionTest, NoRequestSelectsNothing) {
  EXPECT_EQ(select_request({}, ""), "");
}

TEST(PairingSelectionTest, SingleRequestIsPreselected) {
  EXPECT_EQ(select_request(requests_of({"a"}), ""), "a");
}

TEST(PairingSelectionTest, SeveralRequestsSelectNothing) {
  EXPECT_EQ(select_request(requests_of({"a", "b"}), ""), "");
}

TEST(PairingSelectionTest, ChosenRequestStaysSelected) {
  EXPECT_EQ(select_request(requests_of({"a", "b"}), "b"), "b");
}

TEST(PairingSelectionTest, ChosenRequestThatLeftIsNotReplacedAmongSeveral) {
  EXPECT_EQ(select_request(requests_of({"a", "b"}), "c"), "");
}

TEST(PairingNameTest, OrdinaryNameIsKept) {
  EXPECT_EQ(display_name("Jos\xC3\xA9's laptop"), "Jos\xC3\xA9's laptop");
}

TEST(PairingNameTest, ControlAndDirectionCharactersAreRemoved) {
  EXPECT_EQ(display_name("a\r\nb\x1B[31m\xE2\x80\xAEx\xE2\x80\x8By"), "ab[31mxy");
}

TEST(PairingNameTest, LongNameIsTruncated) {
  EXPECT_EQ(display_name(std::string(5000, 'x')), std::string(40, 'x'));
}

TEST(PairingNameTest, LongestNameCanBeStored) {
  std::string name;
  for (int i = 0; i < 100; ++i) {
    name += "\xE4\xB8\xAD";
  }
  EXPECT_TRUE(nvhttp::is_valid_pairing_name(display_name(name)));
}

TEST(PairingNameTest, InvisibleNameGetsAPlaceholder) {
  EXPECT_EQ(display_name(""), "Unnamed device");
  EXPECT_EQ(display_name(" \xE2\x80\x8B\t"), "Unnamed device");
}

TEST(PairingNameTest, InvalidUtf8StaysStorable) {
  EXPECT_TRUE(nvhttp::is_valid_pairing_name(display_name(std::string(200, '\xFF'))));
}

TEST_F(PairingDialogTest, PairNeedsFourDigits) {
  expect_passes([]() {
    add_request("a");
    const window_t window;
    window.pin->setText("123");
    EXPECT_FALSE(window.pair->isEnabled());
    window.pin->setText("1234");
    EXPECT_TRUE(window.pair->isEnabled());
  });
}

TEST_F(PairingDialogTest, MarkupInTheNameIsShownAsText) {
  expect_passes([]() {
    add_request("a", "<b>PC</b>");
    const window_t window;
    ASSERT_EQ(window.requests->topLevelItemCount(), 1);
    EXPECT_EQ(window.requests->topLevelItem(0)->text(0).toStdString(), "<b>PC</b>");
    EXPECT_EQ(window.requests->topLevelItem(0)->text(1).toStdString(), "192.0.2.30");
    EXPECT_EQ(window.status->textFormat(), Qt::PlainText);
  });
}

TEST_F(PairingDialogTest, SecondRequestRemovesThePreselection) {
  expect_passes([]() {
    add_request("a");
    const window_t window;
    window.pin->setText("1234");
    ASSERT_TRUE(window.pair->isEnabled());
    add_request("b");
    window.refresh();
    EXPECT_TRUE(window.requests->selectedItems().isEmpty());
    EXPECT_FALSE(window.pair->isEnabled());
    EXPECT_FALSE(window.reject->isEnabled());
  });
}

TEST_F(PairingDialogTest, TypedPinIsNotCarriedToAnotherRequest) {
  expect_passes([]() {
    const auto first = add_request("a");
    add_request("b");
    const window_t window;
    window.choose(first);
    window.pin->setText("1234");
    ASSERT_TRUE(window.pair->isEnabled());
    nvhttp::cancel_pairing(first);
    window.refresh();
    EXPECT_EQ(window.requests->selectedItems().size(), 1);
    EXPECT_TRUE(window.pin->text().isEmpty());
    EXPECT_FALSE(window.pair->isEnabled());
  });
}

TEST_F(PairingDialogTest, FailedPinConsumesTheRequest) {
  expect_passes([]() {
    add_request("a");
    const window_t window;
    window.pin->setText("1234");
    window.pair->click();
    EXPECT_FALSE(window.pin->isEnabled());
    while (!window.pin->isEnabled()) {
      QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
    }
    EXPECT_TRUE(nvhttp::get_pending_pairings().empty());
    EXPECT_EQ(window.requests->topLevelItemCount(), 0);
    EXPECT_TRUE(window.status->text().startsWith("Not paired"));
  });
}

TEST_F(PairingDialogTest, RejectCancelsOnlyTheChosenRequest) {
  expect_passes([]() {
    const auto kept = add_request("a");
    const auto rejected = add_request("b");
    const window_t window;
    window.choose(rejected);
    window.reject->click();
    const auto pending = nvhttp::get_pending_pairings();
    ASSERT_EQ(pending.size(), 1);
    EXPECT_EQ(pending.front().id, kept);
  });
}

TEST_F(PairingDialogTest, RequestThatExpiresWhileOpenDisappears) {
  expect_passes([]() {
    add_request("a");
    const window_t window;
    window.pin->setText("1234");
    nvhttp::expire_pair_sessions(std::chrono::steady_clock::time_point::max());
    window.refresh();
    EXPECT_EQ(window.requests->topLevelItemCount(), 0);
    EXPECT_FALSE(window.pair->isEnabled());
  });
}

TEST_F(PairingDialogTest, ClosingKeepsTheEventLoopRunning) {
  expect_passes([]() {
    const window_t window;
    QMetaObject::invokeMethod(
      qApp,
      [&window]() {
        window.dialog->close();
        // A quit caused by closing would be handled first and end the loop with 0.
        QMetaObject::invokeMethod(
          qApp,
          []() {
            QCoreApplication::exit(42);
          },
          Qt::QueuedConnection
        );
      },
      Qt::QueuedConnection
    );
    EXPECT_EQ(QApplication::exec(), 42);
  });
}

TEST_F(PairingDialogTest, OpeningTwiceShowsOneWindow) {
  expect_passes([]() {
    open_pairing_dialog();
    open_pairing_dialog();
    EXPECT_EQ(std::ranges::count_if(QApplication::topLevelWidgets(), &QWidget::isVisible), 1);
  });
}

#endif
