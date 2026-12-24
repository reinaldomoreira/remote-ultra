/**
 * @file src/remote_ultra/mailbox_client.h
 * @brief Connection to the mailbox, the server that passes sealed messages between the devices of an account.
 */
#pragma once

// standard includes
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

// lib includes
#include <boost/asio/io_context.hpp>
#include <boost/asio/ssl/context.hpp>

namespace remote_ultra::mailbox_client {
  /**
   * @brief Where the mailbox is.
   */
  struct origin_t {
    bool tls;  ///< False only for a test on this computer.
    std::string host;  ///< Name, or an address without brackets.
    std::string port;  ///< Port.
  };

  /**
   * @brief Read the address of the mailbox.
   *
   * @param brand Address of the product: `https://` and a host, or nothing while there is no mailbox.
   * @param test Address that replaces it, or null. Only `http://127.0.0.1:<port>` and `http://[::1]:<port>` count: anything else would let a variable redirect a real account.
   * @return The address, or nothing when there is none.
   */
  std::optional<origin_t> read_origin(std::string_view brand, const char *test);

  /**
   * @brief Get the address this host uses.
   *
   * @return The address, or nothing while there is no mailbox.
   */
  std::optional<origin_t> origin();

  /**
   * @brief Trust the certificate authorities that the system trusts for servers.
   *
   * @param tls Who trusts them.
   */
  void trust_system(boost::asio::ssl::context &tls);

  /**
   * @brief How long to wait. Only tests change it.
   */
  struct waits_t {
    std::chrono::milliseconds first = std::chrono::seconds {1};  ///< Before the first new attempt to listen.
    std::chrono::milliseconds longest = std::chrono::minutes {5};  ///< Between attempts at most, and after another listener took the place.
    std::chrono::milliseconds steady = std::chrono::minutes {5};  ///< A connection that lasted this long starts from `first` again.
    std::chrono::milliseconds step = std::chrono::seconds {15};  ///< For each step of a request.
    std::chrono::milliseconds silence = std::chrono::minutes {2};  ///< Until a silent connection counts as lost. A ping goes out at half of it.
  };

  /**
   * @brief What the mailbox answered to a message.
   */
  struct response_t {
    unsigned status = 0;  ///< HTTP status, or 0 without an answer.
    std::string body;  ///< With 200, the envelope of whoever listens.
    std::chrono::seconds retry_after {};  ///< How long it asks to wait, a minute at most.
  };

  /**
   * @brief A message to send.
   */
  struct message_t {
    std::string envelope;  ///< Envelope.
    std::chrono::milliseconds delay;  ///< How long to wait before sending it.
  };

  /**
   * @brief One thread that listens at the mailbox and sends messages to it. It contacts nobody until told to.
   */
  class client_t {
  public:
    /// Gets an envelope and returns the answer, if any. Called on the thread of the client.
    using handler_t = std::function<std::optional<std::string>(std::string_view envelope)>;
    /// Gets the response to the last message, or null at first, and returns the next message, if any. Called on the thread of the client.
    using next_t = std::function<std::optional<message_t>(const response_t *response)>;

    /**
     * @brief Start the thread.
     *
     * @param origin Where the mailbox is.
     * @param waits How long to wait.
     */
    explicit client_t(origin_t origin, waits_t waits = {});

    /**
     * @brief Close every connection and end the thread. Not to be called on that thread.
     */
    ~client_t();

    client_t(const client_t &) = delete;
    client_t &operator=(const client_t &) = delete;

    /**
     * @brief Listen at an address until the result is destroyed. An answer that is being given then is still sent.
     *
     * @param secret Address secret.
     * @param handler Answers the messages.
     * @return Whether it is connected now.
     */
    [[nodiscard]] std::shared_ptr<const std::atomic<bool>> listen(std::string secret, handler_t handler);

    /**
     * @brief Send messages to an address, one after the other.
     *
     * @param topic Address, in hexadecimal.
     * @param next Gives the messages.
     */
    void exchange(std::string topic, next_t next);

  private:
    struct connection_t;

    std::shared_ptr<connection_t> connection;  ///< What the running operations share.
    std::jthread thread;  ///< Runs them.
  };
}  // namespace remote_ultra::mailbox_client
