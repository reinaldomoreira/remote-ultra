/**
 * @file src/remote_ultra/files.cpp
 * @brief Files sent between the host and the clients that are streaming from it.
 */
// standard includes
#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <deque>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <system_error>
#include <utility>
#include <variant>

// lib includes
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <nlohmann/json.hpp>

// local includes
#include "files.h"
#include "src/config.h"
#include "src/logging.h"
#include "src/uuid.h"
#include "stream_access.h"

// platform includes
#ifdef _WIN32
  // Boost includes it too, after the header of its sockets, which must come first
  #include <Windows.h>
#endif

using namespace std::literals;

namespace remote_ultra::files {
  namespace {
    namespace fs = std::filesystem;
    using response_t = std::shared_ptr<server_t::Response>;

    /**
     * @brief Request, with what only the server's thread may read from its connection.
     */
    struct request_t {
      std::shared_ptr<server_t::Request> http;  ///< The request.
      std::string cert;  ///< Certificate of the client that sent it.

      server_t::Request *operator->() const {
        return http.get();
      }
    };

    using status_e = SimpleWeb::StatusCode;
    using stream_access::sha256;
    using stream_access::stream_t;

    constexpr auto part_suffix = ".ru-part"sv;  ///< End of the name of a file still being received.
    constexpr std::size_t hash_length = 64;  ///< Length of a SHA-256 in hexadecimal.
    constexpr int rename_tries = 20;  ///< Tries to rename a file that another program has open.
    constexpr auto part_lifetime = std::chrono::days {7};  ///< Time an unfinished file is kept.

    /**
     * @brief File a client may read.
     */
    struct offered_t {
      fs::path path;  ///< Where it is; never sent.
      std::string name;  ///< Name, in UTF-8.
      std::uintmax_t size;  ///< Size when it was offered.
      fs::file_time_type modified;  ///< Time of its last change when it was offered.
    };

    /**
     * @brief Files that were on the clipboard when a client asked.
     */
    struct offer_t {
      std::string id;  ///< Random name of the offer.
      std::vector<offered_t> files;  ///< The files.
    };

    /**
     * @brief Piece of a file sent by a client.
     */
    struct piece_t {
      std::string id;  ///< Identity of the file, given by its sender.
      std::string name;  ///< Safe name.
      std::uintmax_t size;  ///< Size of the whole file.
      std::uintmax_t offset;  ///< Position of the piece.
      std::string body;  ///< The piece, or nothing to ask where to resume.
    };

    /**
     * @brief Answer to a client.
     */
    struct answer_t {
      status_e status;  ///< HTTP status.
      std::uintmax_t stored = 0;  ///< Bytes of the file received so far.
      std::string name;  ///< Final name of a finished file.
      std::string body;  ///< Content of the answer.
      std::string type;  ///< MIME type of the content.
    };

    /**
     * @brief Access the offers of each stream, protected by the mutex of the streams.
     *
     * @return Offers that are never destroyed: streams may outlive static objects.
     */
    std::map<const stream_t *, std::deque<offer_t>> &offers() {
      static auto *instance = new std::map<const stream_t *, std::deque<offer_t>>;  // NOSONAR(cpp:S5025): intentionally leaked
      return *instance;
    }

    /**
     * @brief Send an answer.
     *
     * @param response Response to fill.
     * @param answer Answer to send.
     */
    void reply(const response_t &response, const answer_t &answer) {
      SimpleWeb::CaseInsensitiveMultimap headers {{"X-Remote-Ultra-Files", std::to_string(answer.stored)}};
      if (!answer.name.empty()) {
        headers.emplace("X-Remote-Ultra-File-Name", SimpleWeb::Percent::encode(answer.name));
      }
      if (!answer.type.empty()) {
        headers.emplace("Content-Type", answer.type);
      }
      response->write(answer.status, answer.body, headers);
    }

    /**
     * @brief Check that a text is a SHA-256 as we write them.
     *
     * @param text Text to check.
     * @return True for 64 lowercase hexadecimal digits.
     */
    bool is_hash(std::string_view text) {
      return text.size() == hash_length && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
    }

    /**
     * @brief Find a value sent by a client.
     *
     * @param fields Headers or query.
     * @param name Name of the value.
     * @return The value, empty when it is missing.
     */
    std::string field(const SimpleWeb::CaseInsensitiveMultimap &fields, const std::string &name) {
      const auto found = fields.find(name);
      return found == fields.end() ? ""s : found->second;
    }

    /**
     * @brief Read a size or a position.
     *
     * @param text Decimal digits and nothing else.
     * @return The number, or nothing when it is malformed or larger than any file.
     */
    std::optional<std::uintmax_t> number(std::string_view text) {
      std::uintmax_t value;
      const auto *const end = text.data() + text.size();
      const auto [parsed, error] = std::from_chars(text.data(), end, value);
      if (error != std::errc {} || parsed != end || value > std::numeric_limits<std::int64_t>::max()) {
        return std::nullopt;
      }
      return value;
    }

    /**
     * @brief Write a path in UTF-8.
     *
     * @param path Path to write.
     * @return The text.
     */
    std::string to_utf8(const fs::path &path) {
      const auto text = path.u8string();
      return {text.begin(), text.end()};
    }

    /**
     * @brief Create a file, never opening one that exists nor following a link.
     *
     * @param path File to create.
     * @return False when something has that name already.
     */
    bool create_new(const fs::path &path) {
      if (is_link(path)) {
        return false;  // Windows would create the target of a broken one.
      }
#ifdef _WIN32
      auto *const file = _wfopen(path.c_str(), L"wbx");
#else
      auto *const file = std::fopen(path.c_str(), "wbx");
#endif
      if (file) {
        std::fclose(file);
        return true;
      }
      const auto error = errno;
      // Windows denies access to a name that a folder has.
      if (std::error_code ec; error == EEXIST || fs::exists(path, ec)) {
        return false;
      }
      throw std::system_error {error, std::generic_category()};
    }

    /**
     * @brief Rename a file without replacing anything.
     *
     * @param from File to rename.
     * @param to New name.
     * @return Error, `file_exists` when something has the name.
     */
    std::error_code rename_new(const fs::path &from, const fs::path &to) {
#ifdef _WIN32
      if (MoveFileExW(from.c_str(), to.c_str(), 0)) {
        return {};
      }
      const auto error = GetLastError();
      if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) {
        return std::make_error_code(std::errc::file_exists);
      }
      return {static_cast<int>(error), std::system_category()};
#else
      if (!create_new(to)) {
        return std::make_error_code(std::errc::file_exists);
      }
      std::error_code ec;
      fs::rename(from, to, ec);
      if (ec) {
        std::error_code ignored;
        fs::remove(to, ignored);
      }
      return ec;
#endif
    }

    /**
     * @brief Check whether a file can't be renamed only because another program has it open, such as a virus scanner or an indexer.
     *
     * @param ec Error of rename_new().
     * @return True when it is worth another try. Only Windows refuses.
     */
    bool is_in_use([[maybe_unused]] const std::error_code &ec) {
#ifdef _WIN32
      return ec.category() == std::system_category() && (ec.value() == ERROR_SHARING_VIOLATION || ec.value() == ERROR_LOCK_VIOLATION || ec.value() == ERROR_ACCESS_DENIED);
#else
      return false;
#endif
    }

    /**
     * @brief Check for the name of a file still being received.
     *
     * @param name Name, of any file: it may be no valid text.
     * @return True for the names that receive() makes.
     */
    bool is_part(const fs::path &name) {
      std::string text;
      for (const auto unit : name.native()) {
        text += static_cast<char>(unit);
      }
      return text.size() == 1 + hash_length + part_suffix.size() && text.starts_with('.') && text.ends_with(part_suffix) && is_hash(std::string_view {text}.substr(1, hash_length)) && name == fs::path {text};
    }

    /**
     * @brief Remove the files whose transfer stopped long ago.
     *
     * @param folder Folder that receives the files.
     */
    void remove_old_parts(const fs::path &folder) {
      const auto limit = fs::file_time_type::clock::now() - part_lifetime;
      std::error_code ec;
      for (fs::directory_iterator entry {folder, ec}, end; !ec && entry != end; entry.increment(ec)) {
        if (!is_part(entry->path().filename())) {
          continue;
        }
        std::error_code failed;  // One file that cannot be read or removed is no reason to stop.
        if (!is_link(entry->path()) && entry->is_regular_file(failed) && entry->last_write_time(failed) < limit && !failed) {
          fs::remove(entry->path(), failed);
        }
      }
    }

    /**
     * @brief Give a complete file its name, or the first free one after it. Never replaces a file.
     *
     * @param user Access to the user.
     * @param part File to rename.
     * @param name Safe name.
     * @return Final name.
     */
    std::string finish(const user_t &user, const fs::path &part, const std::string &name) {
      mark_downloaded(part);  // Before anyone sees it under its own name.
      const auto dot = name.rfind('.');
      const auto stem = name.substr(0, dot == 0 ? std::string::npos : dot);
      int tries = 1;
      for (int copy = 0; copy < 1000; ++copy) {
        const auto unique = copy ? std::format("{} ({}){}", stem, copy, name.substr(stem.size())) : name;
        const auto path = part.parent_path() / fs::path {std::u8string {unique.begin(), unique.end()}};
        auto ec = rename_new(part, path);
        for (; is_in_use(ec) && tries < rename_tries; ++tries) {
          user.wait();
          ec = rename_new(part, path);
        }
        if (!ec) {
          return unique;
        }
        if (ec != std::errc::file_exists) {
          throw std::system_error {ec};
        }
      }
      throw std::system_error {std::make_error_code(std::errc::file_exists)};
    }

    /**
     * @brief Name the file that keeps what has arrived of another.
     *
     * @param cert Certificate of the sender, so that no client can touch the unfinished files of another.
     * @param id Identity of the file.
     * @return File name.
     */
    std::string part_name(const std::string &cert, const std::string &id) {
      return std::format(".{}{}", sha256(cert + id), part_suffix);
    }

    /**
     * @brief Store a piece of a file. Runs as the signed-in user.
     *
     * @param user Access to the user.
     * @param piece Piece to store.
     * @param cert Certificate of the sender.
     * @return Answer to the client.
     */
    answer_t receive(const user_t &user, const piece_t &piece, const std::string &cert) {
      const auto folder = user.folder();
      if (folder.empty()) {
        throw std::system_error {std::make_error_code(std::errc::no_such_file_or_directory)};
      }
      if (piece.offset == 0) {
        remove_old_parts(folder);
      }

      const auto part = folder / part_name(cert, piece.id);
      const bool exists = fs::exists(part);
      if (is_link(part) || (exists && !fs::is_regular_file(part))) {
        throw std::system_error {std::make_error_code(std::errc::operation_not_permitted)};
      }
      const auto stored = exists ? fs::file_size(part) : 0;
      if (!piece.body.empty() && piece.offset != stored) {
        return {status_e::client_error_conflict, stored};
      }
      if (stored > piece.size || piece.body.size() > piece.size - stored) {
        return {status_e::client_error_bad_request, stored};
      }
      const auto missing = piece.size - stored;
      if (missing > 0 && !has_room(user.available(folder), missing)) {
        return {status_e::server_error_insufficient_storage, stored};
      }
      if (missing > 0 && piece.body.empty()) {
        return {status_e::success_ok, stored};
      }

      if (!exists && !create_new(part)) {
        throw std::system_error {std::make_error_code(std::errc::file_exists)};
      }
      if (!piece.body.empty()) {
        std::ofstream file {part, std::ios::binary | std::ios::app};
        file.write(piece.body.data(), static_cast<std::streamsize>(piece.body.size()));
        file.close();
        if (!file) {
          throw std::system_error {std::make_error_code(std::errc::io_error)};
        }
      }
      if (piece.body.size() < missing) {
        return {status_e::success_ok, stored + piece.body.size()};
      }
      return {status_e::success_created, piece.size, finish(user, part, piece.name)};
    }

    /**
     * @brief Accept a piece of a file from a client.
     *
     * @param user Access to the user.
     * @param request Request with the piece.
     * @return Answer to the client.
     */
    answer_t post(const user_t &user, const request_t &request) {
      const auto &headers = request->header;
      const auto name = clean_name(SimpleWeb::Percent::decode(field(headers, "X-Remote-Ultra-File-Name")));
      const auto size = number(field(headers, "X-Remote-Ultra-File-Size"));
      const auto offset = number(field(headers, "X-Remote-Ultra-File-Offset"));
      auto id = field(headers, "X-Remote-Ultra-File-Id");
      if (!name || !size || !offset || !is_hash(id)) {
        return {status_e::client_error_bad_request};
      }
      const piece_t piece {std::move(id), *name, *size, *offset, request->content.string()};
      answer_t answer {status_e::server_error_not_implemented};
      user.run([&]() {
        answer = receive(user, piece, request.cert);
      });
      return answer;
    }

    /**
     * @brief Offer the files that are on the clipboard now.
     *
     * @param user Access to the user.
     * @param request Request for the list.
     * @return Answer to the client.
     */
    answer_t list(const user_t &user, const request_t &request) {
      const auto paths = user.clipboard();
      if (!paths) {
        return {status_e::server_error_not_implemented};
      }
      if (paths->size() > max_copied) {
        return {status_e::client_error_payload_too_large};
      }

      offer_t offer {uuid_util::uuid_t::generate().string(), {}};
      std::size_t folders = 0;
      const bool signed_in = user.run([&]() {
        for (const auto &path : *paths) {
          try {
            if (const auto status = fs::status(path); fs::is_directory(status)) {
              ++folders;
            } else if (fs::is_regular_file(status)) {
              offer.files.push_back({path, to_utf8(path.filename()), fs::file_size(path), fs::last_write_time(path)});
            }
          } catch (const fs::filesystem_error &) {
            continue;  // Out of the user's reach, or with a name that is no valid text.
          }
        }
      });
      if (!signed_in) {
        return {status_e::server_error_not_implemented};
      }

      auto files = nlohmann::json::array();
      for (const auto &file : offer.files) {
        const auto modified = std::chrono::duration_cast<std::chrono::milliseconds>(fs::file_time_type::clock::to_sys(file.modified).time_since_epoch()).count();
        files.push_back({
          {"id", sha256(std::format("{}{}{}{}{}", file.name, '\0', file.size, '\0', modified))},
          {"name", file.name},
          {"size", file.size},
        });
      }
      const nlohmann::json listing {{"offer", offer.id}, {"files", std::move(files)}, {"folders", folders}};
      // A name on Linux may be no valid text.
      auto body = listing.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

      // Asked again: the stream may have ended meanwhile, and its offers with it.
      const std::scoped_lock lock {stream_access::mutex()};
      const auto *const stream = stream_access::authorize(request->header, request.cert);
      if (!stream) {
        return {status_e::client_error_forbidden};
      }
      auto &kept = offers()[stream];
      kept.push_back(std::move(offer));
      if (kept.size() > max_offers) {
        kept.pop_front();
      }
      return {status_e::success_ok, 0, {}, std::move(body), "application/json"};
    }

    /**
     * @brief Find a file among those offered to the stream of a request.
     *
     * @param request Request for the file.
     * @param id Offer.
     * @param index Position in the offer.
     * @return The file, or the status to answer.
     */
    std::variant<offered_t, status_e> find(const request_t &request, const std::string &id, std::uintmax_t index) {
      const std::scoped_lock lock {stream_access::mutex()};
      const auto *const stream = stream_access::authorize(request->header, request.cert);
      if (!stream) {
        return status_e::client_error_forbidden;
      }
      const auto &kept = offers()[stream];
      const auto offer = std::ranges::find(kept, id, &offer_t::id);
      if (offer == kept.end()) {
        return status_e::client_error_gone;
      }
      if (index >= offer->files.size()) {
        return status_e::client_error_bad_request;
      }
      return offer->files[index];
    }

    /**
     * @brief Send a piece of an offered file.
     *
     * @param user Access to the user.
     * @param request Request for the piece.
     * @param query Its query.
     * @return Answer to the client.
     */
    answer_t get(const user_t &user, const request_t &request, const SimpleWeb::CaseInsensitiveMultimap &query) {
      const auto index = number(field(query, "index"));
      const auto offset = number(field(query, "offset"));
      const auto length = query.contains("length") ? number(field(query, "length")) : max_chunk;
      if (!index || !offset || !length || *length == 0 || *length > max_chunk) {
        return {status_e::client_error_bad_request};
      }
      const auto found = find(request, field(query, "offer"), *index);
      if (const auto *const status = std::get_if<status_e>(&found)) {
        return {*status};
      }
      const auto &file = std::get<offered_t>(found);
      if (*offset >= file.size) {
        return {status_e::client_error_bad_request};
      }

      answer_t answer {status_e::server_error_not_implemented};
      user.run([&]() {
        const auto is_same = [&file]() {
          std::error_code ec;
          return fs::is_regular_file(file.path, ec) && fs::file_size(file.path, ec) == file.size && fs::last_write_time(file.path, ec) == file.modified && !ec;
        };
        answer = {status_e::client_error_gone};
        if (!is_same()) {
          return;
        }
        std::string body(std::min(*length, file.size - *offset), '\0');
        std::ifstream input {file.path, std::ios::binary};
        input.seekg(static_cast<std::streamoff>(*offset));
        if (input.read(body.data(), static_cast<std::streamsize>(body.size())) && is_same()) {
          answer = {status_e::success_ok, 0, {}, std::move(body), "application/octet-stream"};
        }
      });
      return answer;
    }

    /**
     * @brief Remove the unfinished file of a client that lost its access.
     *
     * @param user Access to the user.
     * @param name Name given by part_name().
     */
    void discard(const user_t &user, const std::string &name) {
      user.run([&user, &name]() {
        if (const auto folder = user.folder(); !folder.empty()) {
          std::error_code ec;  // The next transfer tries again once it is old.
          fs::remove(folder / name, ec);
        }
      });
    }

    /**
     * @brief Do what a request asks.
     *
     * @param user Access to the user.
     * @param request Request to answer.
     * @return Answer to the client.
     */
    answer_t handle(const user_t &user, const request_t &request) {
      bool allowed;
      bool lost;
      {
        // Here and not when the request arrived: its stream may have ended while it waited.
        const std::scoped_lock lock {stream_access::mutex()};
        const auto *const stream = stream_access::find(request->header, request.cert);
        if (!stream) {
          return {status_e::client_error_forbidden};
        }
        allowed = stream_access::may_use(*stream);  // Every piece asks again, so a transfer stops as soon as this says no.
        lost = !allowed && stream->is_running();  // Asked last: a stream may end between two questions.
      }
      if (!allowed) {
        // Not after a stream that ended, which another one may continue.
        if (const auto id = field(request->header, "X-Remote-Ultra-File-Id"); lost && request->method == "POST" && is_hash(id)) {
          discard(user, part_name(request.cert, id));
        }
        return {status_e::client_error_forbidden};
      }
      if (request->content.size() > max_chunk) {
        return {status_e::client_error_payload_too_large};
      }
      if (request->method == "POST") {
        return post(user, request);
      }
      const auto query = request->parse_query_string();
      return query.contains("offer") ? get(user, request, query) : list(user, request);
    }

    /**
     * @brief Read one character of a UTF-8 text.
     *
     * @param text Text that starts with the character.
     * @return Its code point and length in bytes; the length is 0 when it is malformed.
     */
    std::pair<char32_t, std::size_t> decode(std::string_view text) {
      const auto first = static_cast<unsigned char>(text[0]);
      if (first < 0x80) {
        return {first, 1};
      }
      const std::size_t length = first >= 0xF0 ? 4 : first >= 0xE0 ? 3 :
                                                                     2;
      if (first < 0xC0 || first > 0xF7 || text.size() < length) {
        return {0, 0};
      }
      char32_t point = first & (0x7F >> length);
      for (const char next : text.substr(1, length - 1)) {
        if ((next & 0xC0) != 0x80) {
          return {0, 0};
        }
        point = point << 6 | (next & 0x3F);
      }
      constexpr std::array<char32_t, 5> smallest {0, 0, 0x80, 0x800, 0x10000};
      const bool valid = point >= smallest[length] && point <= 0x10FFFF && (point < 0xD800 || point > 0xDFFF);
      return {point, valid ? length : 0};
    }

    /**
     * @brief Check for a name that Windows gives to a device, whatever its extension.
     *
     * @param name Name to check, in capitals.
     * @return True when it is reserved.
     */
    bool is_device(std::string_view name) {
      name = name.substr(0, name.find('.'));
      name = name.substr(0, name.find_last_not_of(' ') + 1);
      constexpr std::array devices {"CON"sv, "PRN"sv, "AUX"sv, "NUL"sv, "CONIN$"sv, "CONOUT$"sv};
      if (std::ranges::contains(devices, name)) {
        return true;
      }
      if (!name.starts_with("COM") && !name.starts_with("LPT")) {
        return false;
      }
      // The superscript digits count too.
      constexpr std::array ports {"0"sv, "1"sv, "2"sv, "3"sv, "4"sv, "5"sv, "6"sv, "7"sv, "8"sv, "9"sv, "\u00B9"sv, "\u00B2"sv, "\u00B3"sv};
      return std::ranges::contains(ports, name.substr(3));
    }
  }  // namespace

  std::optional<std::string> clean_name(std::string_view name) {
    name.remove_prefix(name.find_last_of("/\\") + 1);
    std::string clean;
    while (!name.empty()) {
      const auto [point, length] = decode(name);
      if (length == 0 || point < 0x20 || (point >= 0x7F && point < 0xA0) || (point < 0x80 && "<>:\"|?*"sv.contains(static_cast<char>(point)))) {
        return std::nullopt;
      }
      // They make "gpj.exe" read as "exe.jpg".
      const bool is_override = point == 0x061C || point == 0x200E || point == 0x200F || (point >= 0x202A && point <= 0x202E) || (point >= 0x2066 && point <= 0x2069);
      if (!is_override) {
        clean += name.substr(0, length);
      }
      name.remove_prefix(length);
    }
    if (clean.empty() || clean.size() > max_name || clean.ends_with('.') || clean.ends_with(' ')) {
      return std::nullopt;
    }
    std::string capitals {clean};
    std::ranges::transform(capitals, capitals.begin(), [](char letter) {
      return letter >= 'a' && letter <= 'z' ? static_cast<char>(letter - 'a' + 'A') : letter;
    });
    // Ours would be taken for a file still being received.
    if (is_device(capitals) || capitals.ends_with(".RU-PART")) {
      return std::nullopt;
    }
    return clean;
  }

  std::shared_ptr<void> mount(server_t &server, user_t user) {
    // Without the resource a client sees a host that has no such feature. Files can do no less than a keyboard.
    if (!config::input.file_transfer || !config::input.keyboard) {
      return nullptr;
    }
    [[maybe_unused]] static const auto following = []() {
      stream_access::observe({
        [](const stream_t &) {
        },
        [](const stream_t &stream) {
          offers().erase(&stream);
        },
      });
      return true;
    }();

    // One thread of its own: a slow disk must not stop the server, and requests for one file must not cross.
    const auto worker = std::make_shared<boost::asio::thread_pool>(1);
    auto &resource = server.resource["^/remote-ultra/files$"];
    resource["GET"] = resource["POST"] = [worker = std::weak_ptr {worker}, user = std::make_shared<const user_t>(std::move(user))](const response_t &response, const std::shared_ptr<server_t::Request> &http) {
      const auto pool = worker.lock();
      if (!pool) {
        return;
      }
      boost::asio::post(*pool, [user, response, request = request_t {http, nvhttp::client_cert(*http)}]() {
        try {
          reply(response, handle(*user, request));
        } catch (const std::system_error &error) {
          // Not what(), which has the path.
          BOOST_LOG(warning) << "File transfer failed: "sv << error.code().message();
          reply(response, {status_e::server_error_internal_server_error});
        } catch (const std::exception &) {
          BOOST_LOG(warning) << "File transfer failed"sv;
          reply(response, {status_e::server_error_internal_server_error});
        }
      });
    };

    return worker;  // Its end drops what waits, while the server can still take the answers.
  }
}  // namespace remote_ultra::files
