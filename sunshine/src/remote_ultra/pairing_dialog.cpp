/**
 * @file src/remote_ultra/pairing_dialog.cpp
 * @brief Window that approves pairing requests on the host, without the web UI.
 */
// local includes
#include "pairing_dialog.h"

#if defined(SUNSHINE_TRAY) && SUNSHINE_TRAY >= 1

  // standard includes
  #include <algorithm>
  #include <chrono>
  #include <exception>
  #include <thread>
  #include <utility>

  // local includes
  #include "desktop_texts.h"
  #include "interfaces.h"
  #include "src/config.h"
  #include "src/logging.h"
  #include "src/network.h"
  #include "src/rtsp.h"
  #include "src/stream.h"

  // lib includes, after the others because Qt defines macros such as `emit` and `slots`
  #include <QApplication>
  #include <QComboBox>
  #include <QDialog>
  #include <QHBoxLayout>
  #include <QHeaderView>
  #include <QHideEvent>
  #include <QLabel>
  #include <QLineEdit>
  #include <QPointer>
  #include <QPushButton>
  #include <QRegularExpression>
  #include <QRegularExpressionValidator>
  #include <QSignalBlocker>
  #include <QTimer>
  #include <QTreeWidget>
  #include <QVBoxLayout>

using namespace std::literals;

namespace remote_ultra::pairing {
  using desktop_texts::translated;

  namespace {
    /**
     * @brief Get a text of the window in the user's language.
     *
     * @param english The text in English.
     * @return The text to show.
     */
    QString text(const char *english) {
      return QString::fromUtf8(translated(english));
    }

    /**
     * @brief The pairing window.
     */
    class dialog_t: public QDialog {
    public:
      /**
       * @brief Build the window.
       *
       * @param is_streaming Whether a remote user could be controlling this computer.
       */
      explicit dialog_t(std::function<bool()> is_streaming):
          is_streaming_ {std::move(is_streaming)} {
        setWindowTitle(text("Pair a Device"));
        // Closing the last window would otherwise end the tray's event loop, and the host with it.
        setAttribute(Qt::WA_QuitOnClose, false);

        help_->setObjectName(QStringLiteral("help"));
        help_->setTextFormat(Qt::PlainText);
        help_->setWordWrap(true);

        requests_->setObjectName(QStringLiteral("requests"));
        requests_->setAccessibleName(text("Devices asking to pair"));
        requests_->setHeaderLabels({text("Device name (not verified)"), text("Address")});
        requests_->setRootIsDecorated(false);
        requests_->setUniformRowHeights(true);
        requests_->header()->setStretchLastSection(false);
        requests_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        requests_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);

        auto *pin_label = new QLabel(QStringLiteral("PIN:"));
        pin_label->setBuddy(pin_);
        pin_->setObjectName(QStringLiteral("pin"));
        pin_->setMaxLength(4);
        pin_->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[0-9]{4}")), pin_));

        pair_->setObjectName(QStringLiteral("pair"));
        pair_->setDefault(true);
        reject_->setObjectName(QStringLiteral("reject"));
        reject_->setAutoDefault(false);

        who_->setObjectName(QStringLiteral("who"));
        who_->setAccessibleName(text("Who is pairing"));
        who_->addItems({text("Whose device is it?"), text("My device: full control, always"), text("A guest")});
        level_->setObjectName(QStringLiteral("level"));
        level_->setAccessibleName(text("What the guest may do"));
        level_->addItem(text("View only"), QVariant::fromValue(static_cast<int>(access::level_e::view)));
  #ifndef __APPLE__  // no gamepads there
        level_->addItem(text("Gamepad only"), QVariant::fromValue(static_cast<int>(access::level_e::gamepad)));
  #endif
        level_->addItem(text("Full control"), QVariant::fromValue(static_cast<int>(access::level_e::full)));
        duration_->setObjectName(QStringLiteral("duration"));
        duration_->setAccessibleName(text("How long the guest has access"));
        duration_->addItem(text("For 2 hours"), 2 * 60 * 60);
        duration_->addItem(text("For 1 day"), 24 * 60 * 60);
        duration_->addItem(text("For 1 week"), 7 * 24 * 60 * 60);
        duration_->addItem(text("Until I remove it"), 0);
        warning_->setObjectName(QStringLiteral("warning"));
        warning_->setTextFormat(Qt::PlainText);
        warning_->setWordWrap(true);
        paired_as_->setObjectName(QStringLiteral("paired_as"));
        paired_as_->setTextFormat(Qt::PlainText);
        paired_as_->setWordWrap(true);
        addresses_->setTextFormat(Qt::PlainText);
        addresses_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        addresses_->setWordWrap(true);

        status_->setObjectName(QStringLiteral("status"));
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);

        auto *controls = new QHBoxLayout;
        controls->addWidget(pin_label);
        controls->addWidget(pin_);
        controls->addWidget(pair_);
        controls->addWidget(reject_);
        auto *choice = new QHBoxLayout;
        choice->addWidget(who_, 1);
        choice->addWidget(level_);
        choice->addWidget(duration_);
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(addresses_);
        layout->addWidget(help_);
        layout->addWidget(requests_);
        layout->addWidget(paired_as_);
        layout->addLayout(choice);
        layout->addWidget(warning_);
        layout->addLayout(controls);
        layout->addWidget(status_);
        resize(520, 400);
        pin_->setFocus();

        connect(requests_, &QTreeWidget::itemSelectionChanged, this, [this]() {
          chosen_ = selected();
          had_selection_ = true;
          forget_choice();
          update_controls();
        });
        for (const auto *box : {who_, level_}) {
          connect(box, &QComboBox::currentIndexChanged, this, [this]() {
            update_controls();
          });
        }
        connect(pin_, &QLineEdit::textChanged, this, [this]() {
          update_controls();
        });
        connect(pair_, &QPushButton::clicked, this, [this]() {
          pair();
        });
        connect(reject_, &QPushButton::clicked, this, [this]() {
          const bool rejected = nvhttp::cancel_pairing(selected());
          status_->setText(rejected ? text("Request rejected.") : text("The request had already ended."));
          refresh();
        });
        connect(&refresh_timer_, &QTimer::timeout, this, [this]() {
          refresh();
        });
        refresh_timer_.setInterval(1s);
        update_controls();
      }

    protected:
      /**
       * @brief Follow the requests while the window is visible.
       *
       * @param event Show event.
       */
      void showEvent(QShowEvent *event) override {
        show_addresses();
        refresh();
        refresh_timer_.start();
        QDialog::showEvent(event);
      }

      /**
       * @brief Forget what was typed once the window is closed.
       *
       * @param event Hide event.
       */
      void hideEvent(QHideEvent *event) override {
        refresh_timer_.stop();
        // A spontaneous event only means that the window was minimized.
        if (!event->spontaneous()) {
          pin_->clear();
          if (!pairing_) {
            status_->clear();
          }
          const QSignalBlocker blocker {requests_};
          requests_->clear();
          pending_.clear();
          chosen_.clear();
          forget_choice();
          had_selection_ = false;
          streaming_ = false;
          update_controls();
        }
        QDialog::hideEvent(event);
      }

    private:
      /**
       * @brief Get the selected request.
       *
       * @return Identifier of the request, or empty for none.
       */
      std::string selected() const {
        const auto items = requests_->selectedItems();
        return items.isEmpty() ? std::string {} : items.front()->data(0, Qt::UserRole).toString().toStdString();
      }

      /**
       * @brief Get the selected request if it came through an invitation link.
       *
       * @return The request, or null.
       */
      const nvhttp::pending_pairing_t *invitation() const {
        const auto request = std::ranges::find(pending_, selected(), &nvhttp::pending_pairing_t::id);
        return request != pending_.end() && request->invitation ? &*request : nullptr;
      }

      /**
       * @brief Ask again who is pairing: the answer belongs to one request. Who was invited is always a guest.
       */
      void forget_choice() {
        who_->setCurrentIndex(invitation() ? guest : 0);
        level_->setCurrentIndex(0);
        duration_->setCurrentIndex(0);
      }

      /**
       * @brief Show where another device finds this computer.
       */
      void show_addresses() {
        QStringList found;
        for (const auto &[address, prefix, interface_index, stable] : interfaces::addresses()) {
          constexpr std::uint32_t link_local = 0xA9FE;  // 169.254.0.0/16
          if (address.is_v4() && !address.is_loopback() && address.to_v4().to_uint() >> 16 != link_local) {
            found += QString::fromStdString(net::addr_to_normalized_string(address));
          }
        }
        addresses_->setText(text("Address of this computer: %1").arg(found.join(QStringLiteral(", "))));
        addresses_->setVisible(!found.isEmpty());
      }

      /**
       * @brief Get the access the owner chose.
       *
       * @return Full access without end for an own device, or what the guest gets.
       */
      access::grant_t grant() const {
        if (who_->currentIndex() == own_device) {
          return access::make_grant(access::level_e::full, 0);
        }
        return access::make_grant(static_cast<access::level_e>(level_->currentData().toInt()), duration_->currentData().toLongLong());
      }

      /**
       * @brief Enable only the controls that can act now.
       */
      void update_controls() {
        const bool can_act = !pairing_ && !requests_->selectedItems().isEmpty();
        requests_->setEnabled(!pairing_);
        pin_->setEnabled(!pairing_ && !streaming_);
        pair_->setEnabled(can_act && !streaming_ && pin_->hasAcceptableInput() && who_->currentIndex() > 0);
        reject_->setEnabled(can_act);

        const bool is_guest = who_->currentIndex() == guest;
        const auto *const invited = invitation();
        who_->setEnabled(can_act && !streaming_ && !invited);
        help_->setText(
          invited ? text("Type the four digits that your friend tells you, best in a call: their app shows them.\nAnyone who has the link can send a request under any name.") :
                    text("Start pairing on the other device, choose it here and type the PIN it shows.\nAny device on the network can send a request under any name: check the address.")
        );
        paired_as_->setVisible(invited && invited->paired_as);
        if (invited && invited->paired_as) {
          paired_as_->setText(text("This device is already paired as \"%1\". Approving replaces its name, what it may do and until when.").arg(QString::fromStdString(display_name(*invited->paired_as))));
        }
        level_->setVisible(is_guest);
        duration_->setVisible(is_guest);
        const auto level = static_cast<access::level_e>(level_->currentData().toInt());
        warning_->setVisible(is_guest && level != access::level_e::view);
        warning_->setText(
          level == access::level_e::full ? text("This person can do anything you can, including approving other devices.") :
                                           text("A gamepad can also reach the desktop where Steam or Game Bar accept one.")
        );
      }

      /**
       * @brief Block pairing while a stream runs: its user could otherwise approve more devices with injected input.
       */
      void update_streaming() {
        if (const bool streaming = is_streaming_(); streaming != streaming_) {
          streaming_ = streaming;
          pin_->clear();
          // Without a password that page is closed, and a stream keeps the app from setting one
          const bool has_page = !config::sunshine.username.empty();
          status_->setText(
            !streaming ? QString {} :
            has_page   ? text("Devices cannot be paired here while this computer is being streamed. End the stream, or use the PIN page of the web UI, which \"This computer\" in " PROJECT_NAME " opens.") :
                         text("Devices cannot be paired here while this computer is being streamed. End the stream first.")
          );
          update_controls();
        }
      }

      /**
       * @brief Show the requests that are waiting now.
       */
      void refresh() {
        update_streaming();
        auto pending = nvhttp::get_pending_pairings();
        if (std::ranges::equal(pending, pending_, {}, &nvhttp::pending_pairing_t::id, &nvhttp::pending_pairing_t::id)) {
          return;
        }
        pending_ = std::move(pending);

        const auto previous = selected();
        const auto next = select_request(pending_, chosen_, !had_selection_);
        if (next != chosen_) {
          chosen_.clear();
        }
        had_selection_ = had_selection_ || !next.empty();
        {
          const QSignalBlocker blocker {requests_};
          requests_->clear();
          for (const auto &request : pending_) {
            auto *item = new QTreeWidgetItem(requests_, {QString::fromStdString(display_name(request.name)), request.invitation ? text("Invitation link") : QString::fromStdString(request.address)});
            item->setData(0, Qt::UserRole, QString::fromStdString(request.id));
            item->setSelected(request.id == next);
          }
        }
        // A typed PIN belongs to the request it was typed for.
        if (next != previous) {
          pin_->clear();
          forget_choice();
        }
        update_controls();
      }

      /**
       * @brief Send the typed PIN to the selected request.
       */
      void pair() {
        // A stream may have started since the last refresh.
        update_streaming();
        if (streaming_) {
          return;
        }

        const auto id = selected();
        const auto request = std::ranges::find(pending_, id, &nvhttp::pending_pairing_t::id);
        if (request == pending_.end()) {
          return;
        }

        const auto name = display_name(request->name);
        // pin() waits for the device to answer. Detached, because joining would freeze the window or delay the host's exit.
        std::thread([self = QPointer<dialog_t> {this}, id, name, pin = pin_->text().toStdString(), grant = grant(), invited = request->invitation]() {
          bool paired = false;
          try {
            paired = nvhttp::pin(id, pin, name, grant);
          } catch (const std::exception &e) {
            BOOST_LOG(warning) << "Pairing failed: "sv << e.what();
          }
          QMetaObject::invokeMethod(
            qApp,
            [self, name, paired, invited]() {
              if (self) {
                self->finish(name, paired, invited);
              }
            },
            Qt::QueuedConnection
          );
        }).detach();
        pairing_ = true;
        status_->setText(text("Pairing..."));
        pin_->clear();
        forget_choice();
        update_controls();
      }

      /**
       * @brief Report the result of a PIN.
       *
       * @param name Shown name of the device.
       * @param paired Whether the device is now paired.
       * @param invited Whether it asked through an invitation link.
       */
      void finish(const std::string &name, const bool paired, const bool invited) {
        pairing_ = false;
        status_->setText(
          paired  ? text("%1 is paired.").arg(QString::fromStdString(name)) :
          invited ? text("Not approved, and the request ended. If your friend's app says that it was approved, it is at another computer, and your friend should close it.") :
                    text("Not paired. The PIN was wrong or the device stopped answering. Start pairing again on the device.")
        );
        refresh();
        update_controls();
      }

      static constexpr int own_device = 1;  ///< Entry of the user's own device in `who_`.
      static constexpr int guest = 2;  ///< Entry of a guest in `who_`.

      QLabel *addresses_ = new QLabel;  ///< Addresses of this computer.
      QComboBox *who_ = new QComboBox;  ///< Whose device it is; the first entry is no answer.
      QComboBox *level_ = new QComboBox;  ///< What the guest may do.
      QComboBox *duration_ = new QComboBox;  ///< How long the guest has access.
      QLabel *warning_ = new QLabel;  ///< What the chosen level also allows.
      QLabel *help_ = new QLabel;  ///< What to do, and what to check.
      QLabel *paired_as_ = new QLabel;  ///< Which paired device the approval replaces.
      QTreeWidget *requests_ = new QTreeWidget;  ///< Requests waiting for approval.
      QLineEdit *pin_ = new QLineEdit;  ///< PIN shown by the device.
      QPushButton *pair_ = new QPushButton(text("Pair"));  ///< Sends the PIN.
      QPushButton *reject_ = new QPushButton(text("Reject"));  ///< Cancels the request.
      QLabel *status_ = new QLabel;  ///< Result of the last action.
      QTimer refresh_timer_ {this};  ///< Refreshes the list while visible.
      std::vector<nvhttp::pending_pairing_t> pending_;  ///< Requests on screen.
      std::string chosen_;  ///< Request the user chose, or empty.
      std::function<bool()> is_streaming_;  ///< Whether a remote user could be controlling this computer.
      bool had_selection_ = false;  ///< Whether a request was selected since the window opened.
      bool streaming_ = false;  ///< Whether pairing is blocked by a stream.
      bool pairing_ = false;  ///< Whether a PIN was sent and its result is pending.
    };
  }  // namespace

  std::string select_request(const std::vector<nvhttp::pending_pairing_t> &requests, const std::string_view chosen, const bool may_preselect) {
    if (std::ranges::find(requests, chosen, &nvhttp::pending_pairing_t::id) != requests.end()) {
      return std::string {chosen};
    }
    // Never replace a request that ended: an attacker can end one and send their own under the same name.
    return may_preselect && requests.size() == 1 ? requests.front().id : std::string {};
  }

  std::string display_name(const std::string_view name) {
    constexpr int max_length = 40;  // At most 120 bytes of UTF-8, below nvhttp::MAX_PAIRING_CLIENT_NAME_SIZE.
    const auto text = QString::fromUtf8(name.data(), static_cast<int>(name.size()));
    QString clean;
    // isPrint() also refuses direction overrides, invisible format characters and surrogates.
    for (const QChar character : text) {
      if (character.isPrint()) {
        clean += character;
      }
    }
    clean = clean.simplified().left(max_length).trimmed();
    return clean.isEmpty() ? translated("Unnamed device") : clean.toStdString();
  }

  std::unique_ptr<QDialog> make_dialog(std::function<bool()> is_streaming) {
    return std::make_unique<dialog_t>(std::move(is_streaming));
  }

  void open_pairing_dialog() {
    // Never destroyed: static destructors can run on another thread than Qt's.
    static auto *dialog = make_dialog(stream::session::any_running).release();
    dialog->setWindowState(dialog->windowState() & ~Qt::WindowMinimized);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
  }
}  // namespace remote_ultra::pairing

#endif
