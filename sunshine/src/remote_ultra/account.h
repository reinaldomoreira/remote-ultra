/**
 * @file src/remote_ultra/account.h
 * @brief This host in an optional account: it joins one, and pairs and unpairs clients as the signed list of devices says.
 */
#pragma once

// standard includes
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include "access.h"
#include "account_format.h"
#include "mailbox_client.h"
#include "src/confighttp.h"

namespace remote_ultra::account {
  /**
   * @brief The mailbox, as an account uses it. The functions are those of mailbox_client::client_t.
   */
  struct mailbox_t {
    std::function<std::shared_ptr<const std::atomic<bool>>(std::string secret, mailbox_client::client_t::handler_t handler)> listen;  ///< Listen at an address.
    std::function<void(std::string topic, mailbox_client::client_t::next_t next)> exchange;  ///< Send messages to an address.
  };

  /**
   * @brief What an account needs to know about its host.
   */
  struct host_t {
    std::string file;  ///< File of the account.
    std::string certificate;  ///< TLS certificate of the host, in PEM.
    std::string name;  ///< Name of the host.
    mailbox_t mailbox;  ///< Used only while the host is in an account or joins one.
    std::function<access::instant_t()> now = access::now;  ///< Reads both clocks.
  };

  /**
   * @brief The account of a host. Its functions can be called from any thread.
   */
  class account_t {
  public:
    /**
     * @brief Load the account and start to listen, if the host is in one.
     *
     * @param host The host.
     */
    explicit account_t(host_t host);

    /**
     * @brief End the account. A message that arrives from here on finds nothing to change.
     */
    ~account_t();

    account_t(const account_t &) = delete;
    account_t &operator=(const account_t &) = delete;

    /**
     * @brief Describe the account for the web UI.
     *
     * @return JSON object without secrets.
     */
    nlohmann::json status();

    /**
     * @brief Start to join an account. status() tells how it goes.
     *
     * @param code Join code, as typed.
     * @throws account_format::refusal_t `bad_code`, `joined`, `joining` or `certificate`.
     */
    void join(std::string_view code);

    /**
     * @brief Tell that both screens show the same digits.
     *
     * @throws account_format::refusal_t `not_joining`, unless there are digits to confirm.
     */
    void confirm();

    /**
     * @brief Stop joining, and forget how the last attempt ended.
     */
    void cancel();

    /**
     * @brief Leave the account: unpair the clients it paired, end their streams and erase it.
     *
     * @throws account_format::refusal_t `not_joined`, or `not_saved` when the host is still in it.
     */
    void leave();

  private:
    /**
     * @brief The account, as the file has it.
     */
    struct membership_t {
      account_format::member_t member;  ///< Keys and list.
      std::string signature;  ///< Signature of the list.
      std::string address_secret;  ///< Address secret of this host.
      bool applied = false;  ///< Whether the clients of the list are paired. False only while joining.
    };

    /**
     * @brief An attempt to join.
     */
    struct attempt_t {
      account_format::join_keys_t keys;  ///< Keys behind the code.
      account_format::joining_t joining;  ///< What the answers mean.
      std::string open;  ///< Message that asks for the list.
      std::string address_secret;  ///< Address secret of this host.
      std::string state = "looking";  ///< `looking`, `compare`, `waiting` or `failed`.
      std::string reason {};  ///< Why it failed.
      std::string digits {};  ///< Digits to compare.
      std::optional<account_format::progress_t> list {};  ///< List that came before the person confirmed.
      std::chrono::steady_clock::time_point deadline;  ///< When the code is surely over.
      std::chrono::steady_clock::time_point answered;  ///< Last answer.
    };

    std::optional<mailbox_client::message_t> next(const std::shared_ptr<attempt_t> &attempt, const mailbox_client::response_t *response);
    std::optional<std::string> receive(std::string_view envelope, bool recovery_only);
    bool accept(const account_format::verdict_t &verdict);
    void adopt(attempt_t &attempt, const account_format::progress_t &list);
    void expire();
    void load();
    void save(const membership_t &saved);
    void finish_joining();
    void listen();
    void stop_listening();

    std::mutex mutex;  ///< Protects the other members.
    std::optional<membership_t> membership;  ///< The account this host is in.
    std::shared_ptr<attempt_t> attempt;  ///< Current or last attempt to join.
    bool unsaved = false;  ///< Whether the file misses the last change.
    bool unreadable = false;  ///< Whether there is a file that could not be read.
    std::shared_ptr<const std::atomic<bool>> listener;  ///< Keeps it listening at its own address.
    std::string recovery;  ///< Recovery key behind `recovery_listener`.
    std::shared_ptr<const std::atomic<bool>> recovery_listener;  ///< Keeps it listening for recoveries.
    host_t host;  ///< The host. Last, so that the thread of the mailbox ends before the rest goes.
  };

  /**
   * @brief Get the certificate of this host in the form that other devices keep.
   *
   * @param pem Certificate in PEM.
   * @return Certificate in DER.
   * @throws account_format::refusal_t `certificate` when they would not take it, as when an authority issued it, which changes it often.
   */
  std::string own_certificate(const std::string &pem);

  /**
   * @brief Add to an answer how clients reach this host.
   *
   * @param answer Answer to fill.
   */
  void add_addresses(nlohmann::json &answer);

  /**
   * @brief Load the account of this host. Does nothing while there is no mailbox.
   *
   * @return Guard that ends it.
   */
  [[nodiscard]] std::shared_ptr<void> start();

  /**
   * @brief Answer a request of the web UI that changes something, if it is JSON from an authenticated user with a CSRF token.
   *
   * @param response Response.
   * @param request Request.
   * @param act Makes the change. What it throws becomes the `error` of the answer: the reason of a refusal, or `failed`.
   */
  void change(const confighttp::resp_https_t &response, const confighttp::req_https_t &request, const std::function<void()> &act);

  /**
   * @brief Add the routes of the account to the web UI.
   *
   * @param server Server of the web UI.
   */
  void add_routes(confighttp::https_server_t &server);
}  // namespace remote_ultra::account
