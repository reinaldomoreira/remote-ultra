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
  #include "src/logging.h"

  // lib includes, after the others because Qt defines macros such as `emit` and `slots`
  #include <QApplication>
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
  namespace {
    /**
     * @brief The pairing window.
     */
    class dialog_t: public QDialog {
    public:
      /**
       * @brief Build the window.
       */
      dialog_t() {
        setWindowTitle(QStringLiteral("Pair a Device"));
        // Closing the last window would otherwise end the tray's event loop, and the host with it.
        setAttribute(Qt::WA_QuitOnClose, false);

        auto *help = new QLabel(QStringLiteral(
          "Start pairing on the other device, choose it here and type the PIN it shows.\n"
          "Any device on the network can send a request under any name: check the address."
        ));
        help->setTextFormat(Qt::PlainText);
        help->setWordWrap(true);

        requests_->setObjectName(QStringLiteral("requests"));
        requests_->setAccessibleName(QStringLiteral("Devices asking to pair"));
        requests_->setHeaderLabels({QStringLiteral("Device name (not verified)"), QStringLiteral("Address")});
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

        status_->setObjectName(QStringLiteral("status"));
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);

        auto *controls = new QHBoxLayout;
        controls->addWidget(pin_label);
        controls->addWidget(pin_);
        controls->addWidget(pair_);
        controls->addWidget(reject_);
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(help);
        layout->addWidget(requests_);
        layout->addLayout(controls);
        layout->addWidget(status_);
        resize(480, 320);
        pin_->setFocus();

        connect(requests_, &QTreeWidget::itemSelectionChanged, this, [this]() {
          chosen_ = selected();
          update_controls();
        });
        connect(pin_, &QLineEdit::textChanged, this, [this]() {
          update_controls();
        });
        connect(pair_, &QPushButton::clicked, this, [this]() {
          pair();
        });
        connect(reject_, &QPushButton::clicked, this, [this]() {
          const bool rejected = nvhttp::cancel_pairing(selected());
          status_->setText(rejected ? QStringLiteral("Request rejected.") : QStringLiteral("The request had already ended."));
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
       * @brief Enable only the controls that can act now.
       */
      void update_controls() {
        const bool can_act = !pairing_ && !requests_->selectedItems().isEmpty();
        requests_->setEnabled(!pairing_);
        pin_->setEnabled(!pairing_);
        pair_->setEnabled(can_act && pin_->hasAcceptableInput());
        reject_->setEnabled(can_act);
      }

      /**
       * @brief Show the requests that are waiting now.
       */
      void refresh() {
        auto pending = nvhttp::get_pending_pairings();
        if (std::ranges::equal(pending, pending_, {}, &nvhttp::pending_pairing_t::id, &nvhttp::pending_pairing_t::id)) {
          return;
        }
        pending_ = std::move(pending);

        const auto previous = selected();
        const auto next = select_request(pending_, chosen_);
        if (next != chosen_) {
          chosen_.clear();
        }
        {
          const QSignalBlocker blocker {requests_};
          requests_->clear();
          for (const auto &request : pending_) {
            auto *item = new QTreeWidgetItem(requests_, {QString::fromStdString(display_name(request.name)), QString::fromStdString(request.address)});
            item->setData(0, Qt::UserRole, QString::fromStdString(request.id));
            item->setSelected(request.id == next);
          }
        }
        // A typed PIN belongs to the request it was typed for: never carry it to one the user did not choose.
        if (!next.empty() && next != previous) {
          pin_->clear();
        }
        update_controls();
      }

      /**
       * @brief Send the typed PIN to the selected request.
       */
      void pair() {
        const auto id = selected();
        const auto request = std::ranges::find(pending_, id, &nvhttp::pending_pairing_t::id);
        if (request == pending_.end()) {
          return;
        }

        const auto name = display_name(request->name);
        // pin() waits for the device to answer. Detached, because joining would freeze the window or delay the host's exit.
        std::thread([self = QPointer<dialog_t> {this}, id, name, pin = pin_->text().toStdString()]() {
          bool paired = false;
          try {
            paired = nvhttp::pin(id, pin, name);
          } catch (const std::exception &e) {
            BOOST_LOG(warning) << "Pairing failed: "sv << e.what();
          }
          QMetaObject::invokeMethod(
            qApp,
            [self, name, paired]() {
              if (self) {
                self->finish(name, paired);
              }
            },
            Qt::QueuedConnection
          );
        }).detach();
        pairing_ = true;
        status_->setText(QStringLiteral("Pairing..."));
        pin_->clear();
        update_controls();
      }

      /**
       * @brief Report the result of a PIN.
       *
       * @param name Shown name of the device.
       * @param paired Whether the device is now paired.
       */
      void finish(const std::string &name, const bool paired) {
        pairing_ = false;
        status_->setText(
          paired ? QStringLiteral("%1 is paired.").arg(QString::fromStdString(name)) :
                   QStringLiteral("Not paired. The PIN was wrong or the device stopped answering. Start pairing again on the device.")
        );
        refresh();
        update_controls();
      }

      QTreeWidget *requests_ = new QTreeWidget;  ///< Requests waiting for approval.
      QLineEdit *pin_ = new QLineEdit;  ///< PIN shown by the device.
      QPushButton *pair_ = new QPushButton(QStringLiteral("Pair"));  ///< Sends the PIN.
      QPushButton *reject_ = new QPushButton(QStringLiteral("Reject"));  ///< Cancels the request.
      QLabel *status_ = new QLabel;  ///< Result of the last action.
      QTimer refresh_timer_ {this};  ///< Refreshes the list while visible.
      std::vector<nvhttp::pending_pairing_t> pending_;  ///< Requests on screen.
      std::string chosen_;  ///< Request the user chose, or empty.
      bool pairing_ = false;  ///< Whether a PIN was sent and its result is pending.
    };
  }  // namespace

  std::string select_request(const std::vector<nvhttp::pending_pairing_t> &requests, const std::string_view chosen) {
    if (std::ranges::find(requests, chosen, &nvhttp::pending_pairing_t::id) != requests.end()) {
      return std::string {chosen};
    }
    return requests.size() == 1 ? requests.front().id : std::string {};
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
    return clean.isEmpty() ? "Unnamed device"s : clean.toStdString();
  }

  std::unique_ptr<QDialog> make_dialog() {
    return std::make_unique<dialog_t>();
  }

  void open_pairing_dialog() {
    // Never destroyed: static destructors can run on another thread than Qt's.
    static auto *dialog = make_dialog().release();
    dialog->setWindowState(dialog->windowState() & ~Qt::WindowMinimized);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
  }
}  // namespace remote_ultra::pairing

#endif
