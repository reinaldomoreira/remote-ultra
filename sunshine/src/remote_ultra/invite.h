/**
 * @file src/remote_ultra/invite.h
 * @brief Invitation links: whoever has one can ask this host for access, and its owner decides (docs/account-format.md, section 10).
 */
#pragma once

// standard includes
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include "access.h"
#include "mailbox_client.h"
#include "src/confighttp.h"
#include "src/nvhttp.h"

namespace remote_ultra::invite {
  /**
   * @brief What the host answers to a request while it waits.
   */
  struct waiting_t {
    std::string text;  ///< The answer, always the same bytes.
    std::string salt;  ///< Opens the promise about the certificate of the host in it. Sent only with an approval.
  };

  /**
   * @brief A request of a friend.
   */
  struct request_t {
    std::string ask;  ///< Its first message.
    waiting_t waiting;  ///< What the host answers while it waits.
    std::string commit;  ///< Promise of the friend.
    std::string name;  ///< Name of the device, not verified.
    std::string certificate;  ///< Its certificate in DER.
    access::instant_t asked_at;  ///< When it came.
    std::string number = {};  ///< Number that the friend sees, once the request was opened. Never shown or logged.
    std::string code = {};  ///< `approved` or `refused` once it was decided.
    access::instant_t decided_at = {};  ///< When it was approved.
  };

  /**
   * @brief A link and what came through it.
   */
  struct link_t {
    std::string code;  ///< The 33 bytes that the link holds.
    access::instant_t made_at;  ///< When it was made.
    bool cancelled = false;  ///< Whether the owner cancelled it.
    std::map<std::string, request_t, std::less<>> requests = {};  ///< Every request since then, by identifier: a repeated message starts nothing, and no number is given twice.
  };

  /**
   * @brief What the host answers to a message.
   */
  struct verdict_t {
    std::string id;  ///< Identifier of the request.
    std::string code;  ///< Code of the answer.
    bool opened = false;  ///< Whether the owner can see the request from now on.
  };

  /**
   * @brief Judge a message of a friend.
   *
   * @param link The link.
   * @param now Current moment.
   * @param envelope Message.
   * @param make_waiting Makes the answer to a new request from its identifier.
   * @return What to answer.
   * @throws account_format::refusal_t When it gets no answer.
   */
  verdict_t judge(link_t &link, const access::instant_t &now, std::string_view envelope, const std::function<waiting_t(const std::string &id)> &make_waiting);

  /**
   * @brief Decide on a request.
   *
   * @param link The link.
   * @param now Current moment.
   * @param id Identifier of the request.
   * @param number What the owner typed, or nothing to reject it.
   * @return `approved`, `refused`, or `ended` when there is no such request to decide on.
   */
  std::string decide(link_t &link, const access::instant_t &now, std::string_view id, std::optional<std::string_view> number);

  /**
   * @brief What invitations need to know about their host.
   */
  struct host_t {
    std::string certificate;  ///< TLS certificate of the host, in PEM.
    std::string name;  ///< Name of the host.
    std::string page;  ///< Page that the links open.
    std::function<std::shared_ptr<const std::atomic<bool>>(std::string secret, mailbox_client::client_t::handler_t handler)> listen;  ///< Listen at an address of the mailbox. Used only while there is a link.
    std::function<void()> notify;  ///< Tell the owner that somebody asks.
    std::function<access::instant_t()> now = access::now;  ///< Reads both clocks.
  };

  /**
   * @brief The invitation link of a host, if there is one, in memory only. Its functions can be called from any thread.
   */
  class invite_t {
  public:
    /**
     * @brief Start without a link.
     *
     * @param host The host.
     */
    explicit invite_t(host_t host);

    /**
     * @brief End the link. A message that arrives from here on finds nothing to change.
     */
    ~invite_t();

    invite_t(const invite_t &) = delete;
    invite_t &operator=(const invite_t &) = delete;

    /**
     * @brief Describe the link for the web UI.
     *
     * @return JSON object.
     */
    nlohmann::json status();

    /**
     * @brief Make a link and start to listen.
     *
     * @return Its code, for is_needed().
     * @throws account_format::refusal_t `exists` while there is one, or `certificate`.
     */
    std::string make();

    /**
     * @brief End the link. Who was approved keeps their access.
     */
    void cancel();

    /**
     * @brief Stop listening if the time of the link is over. To be called now and then while there is one.
     *
     * @param code Code of a link.
     * @return Whether the host still listens for this link.
     */
    bool is_needed(std::string_view code);

    /**
     * @brief Add the requests that wait for the owner to those of the local network.
     *
     * @param pending List to add to.
     */
    void append_to(std::vector<nvhttp::pending_pairing_t> &pending);

    /**
     * @brief Tell whether a request waits for the owner.
     *
     * @param id Identifier of the request.
     * @return Whether it does.
     */
    bool has_request(std::string_view id);

    /**
     * @brief Reject a request.
     *
     * @param id Identifier of the request.
     * @return Whether it was waiting for the owner.
     */
    bool reject(std::string_view id);

    /**
     * @brief Approve a request if the number is right, and end it otherwise.
     *
     * @param id Identifier of the request.
     * @param number What the owner typed.
     * @param name Name to give the device.
     * @param grant Access to give. Without one nothing happens, and the request goes on waiting.
     * @return Whether the device is paired, or nothing when no such request waits.
     */
    std::optional<bool> approve(std::string_view id, std::string_view number, const std::string &name, const std::optional<access::grant_t> &grant);

  private:
    std::optional<std::string> receive(std::string_view envelope);
    waiting_t make_waiting(const std::string &id) const;
    void settle();

    std::mutex mutex;  ///< Protects the other members.
    std::optional<link_t> link;  ///< The link, also for a short time after its end.
    std::shared_ptr<const std::atomic<bool>> listener;  ///< Keeps the host listening.
    host_t host;  ///< The host. Its `listen` keeps the thread of the mailbox, so the destructor ends that first.
  };

  /**
   * @brief Let the web UI and the pairing window use these invitations.
   *
   * @param invite The invitations.
   * @return Guard that ends them.
   */
  [[nodiscard]] std::shared_ptr<void> serve(std::shared_ptr<invite_t> invite);

  /**
   * @brief Offer invitations. Does nothing while there is no mailbox or no page for the links.
   *
   * @return Guard that ends them.
   */
  [[nodiscard]] std::shared_ptr<void> start();

  // The functions of invite_t, which find nothing while invitations are not available.

  void append_to(std::vector<nvhttp::pending_pairing_t> &pending);  ///< See invite_t::append_to().
  bool has_request(std::string_view id);  ///< See invite_t::has_request().
  bool reject(std::string_view id);  ///< See invite_t::reject().
  std::optional<bool> approve(std::string_view id, std::string_view number, const std::string &name, const std::optional<access::grant_t> &grant);  ///< See invite_t::approve().

  /**
   * @brief Add the routes of the invitations to the web UI.
   *
   * @param server Server of the web UI.
   */
  void add_routes(confighttp::https_server_t &server);
}  // namespace remote_ultra::invite
