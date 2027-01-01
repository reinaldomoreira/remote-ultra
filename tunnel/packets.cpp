#include "packets.h"

#include <algorithm>
#include <openssl/evp.h>

#ifdef _WIN32
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
#else
  #include <arpa/inet.h>
#endif

namespace tunnel {
  namespace {
    using std::chrono::milliseconds;
    using std::chrono::minutes;
    using std::chrono::seconds;

    constexpr milliseconds probe_every {200};
    constexpr seconds probe_for {10};
    constexpr seconds keep_alive_after {5};
    constexpr seconds silent_after {20};
    constexpr minutes idle_after {2};

    constexpr std::uint32_t stun_cookie = 0x2112A442;

    using Nonce = std::array<std::uint8_t, 12>;

    void write_number(std::uint8_t *to, std::uint64_t number, int bytes) {
      for (int i = bytes - 1; i >= 0; i--, number >>= 8) {
        to[i] = std::uint8_t(number);
      }
    }

    std::uint64_t read_number(const std::uint8_t *from, int bytes) {
      std::uint64_t number = 0;
      for (int i = 0; i < bytes; i++) {
        number = number << 8 | from[i];
      }
      return number;
    }

    Nonce nonce_of(const std::uint8_t *packet) {
      Nonce nonce {};
      std::copy(packet + 2, packet + head_size, nonce.begin() + 4);
      return nonce;
    }

    Cipher make_cipher(const Key &key, bool encrypt) {
      Cipher cipher {EVP_CIPHER_CTX_new()};
      if (cipher && EVP_CipherInit_ex(cipher.get(), EVP_aes_256_gcm(), nullptr, key.data(), nullptr, encrypt) != 1) {
        cipher.reset();
      }
      return cipher;
    }
  }  // namespace

  void CipherFree::operator()(EVP_CIPHER_CTX *context) const {
    EVP_CIPHER_CTX_free(context);
  }

  Sealer::Sealer(const Key &key, std::uint64_t counter):
      cipher(make_cipher(key, true)),
      counter(counter) {}

  std::size_t Sealer::seal(std::uint8_t lane, std::uint8_t flow, const std::uint8_t *payload, std::size_t size, std::uint8_t *packet) {
    if (!cipher || size > max_payload) {
      return 0;
    }
    packet[0] = lane;
    packet[1] = flow;
    write_number(packet + 2, counter++, 8);  // also after a failure: a nonce is never used twice
    const auto nonce = nonce_of(packet);
    int length = 0;
    auto *context = cipher.get();
    const bool sealed = EVP_EncryptInit_ex(context, nullptr, nullptr, nullptr, nonce.data()) == 1 &&
                        EVP_EncryptUpdate(context, nullptr, &length, packet, int(head_size)) == 1 &&
                        (size == 0 || EVP_EncryptUpdate(context, packet + head_size, &length, payload, int(size)) == 1) &&
                        EVP_EncryptFinal_ex(context, packet + head_size + size, &length) == 1 &&
                        EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_GET_TAG, 16, packet + head_size + size) == 1;
    return sealed ? size + overhead : 0;
  }

  Opener::Opener(const Key &key):
      cipher(make_cipher(key, false)) {}

  std::optional<std::size_t> Opener::open(const std::uint8_t *packet, std::size_t size, std::uint8_t *payload) {
    if (!cipher || size < overhead || size > max_packet) {
      return std::nullopt;
    }
    const auto counter = read_number(packet + 2, 8);
    const bool ahead = counter > newest;
    if (counter == 0 || (!ahead && (newest - counter >= window || seen[counter % window]))) {
      return std::nullopt;
    }

    const auto nonce = nonce_of(packet);
    const auto length = size - overhead;
    int written = 0;
    auto *context = cipher.get();
    if (EVP_DecryptInit_ex(context, nullptr, nullptr, nullptr, nonce.data()) != 1 ||
        EVP_DecryptUpdate(context, nullptr, &written, packet, int(head_size)) != 1 ||
        (length > 0 && EVP_DecryptUpdate(context, payload, &written, packet + head_size, int(length)) != 1) ||
        EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_SET_TAG, 16, const_cast<std::uint8_t *>(packet + size - 16)) != 1 ||
        EVP_DecryptFinal_ex(context, payload + length, &written) != 1) {
      return std::nullopt;
    }

    if (ahead) {
      if (counter - newest >= window) {
        seen.reset();
      } else {
        for (auto skipped = newest + 1; skipped < counter; skipped++) {
          seen.reset(skipped % window);
        }
      }
      newest = counter;
    }
    seen.set(counter % window);
    return length;
  }

  Path::Path(bool host, std::vector<Address> peer, Time now, bool test, Time wait):
      host(host),
      test(test),
      candidates(std::move(peer)),
      deadline(now + probe_for),
      next_probe(now + wait) {}

  void Path::open(const Address &address, Time now) {
    current = State::open;
    chosen = address;
    answers.clear();
    next_probe = now;
    last_heard = last_sent = last_used = now;
  }

  void Path::received(const Address &from, std::uint8_t step, Time now) {
    if (current == State::probing) {
      if (!usable(from, test)) {
        return;
      }
      if (step == STEP_PROBE && seen_left > 0) {
        seen_left--;
        answers.push_back({from, STEP_SEEN});
      } else if (step == (host ? STEP_CHOSEN : STEP_SEEN)) {
        open(from, now);
      }
    }
    if (current != State::open) {
      return;
    }
    last_heard = now;
    if (step == STEP_KEEP_ALIVE) {
      confirmed = true;
    } else if (step == STEP_CHOSEN && host) {
      answers.push_back({chosen, STEP_KEEP_ALIVE});
    } else if (step == STEP_END) {
      finish(End::closed);
    }
  }

  void Path::heard(Time now) {
    last_heard = now;
    confirmed = true;
  }

  void Path::sent(Time now) {
    last_sent = now;
  }

  void Path::used(Time now) {
    last_used = now;
  }

  void Path::finish(End why) {
    if (current != State::ended) {
      current = State::ended;
      reason = why;
    }
  }

  std::vector<Path::Packet> Path::due(Time now) {
    if (current == State::probing && now >= deadline) {
      finish(End::no_path);
    } else if (current == State::open && now - last_heard >= silent_after) {
      finish(End::silent);
    } else if (current == State::open && now - last_used >= idle_after) {
      finish(End::idle);
    }
    if (current == State::ended) {
      return {};
    }

    auto packets = std::move(answers);
    answers.clear();
    const bool choosing = current == State::open && !host && !confirmed;
    if ((current == State::probing || choosing) && now >= next_probe) {
      next_probe = now + probe_every;
      if (choosing) {
        packets.push_back({chosen, STEP_CHOSEN});
      } else {
        for (const auto &candidate : candidates) {
          packets.push_back({candidate, STEP_PROBE});
        }
      }
    }
    if (current == State::open && packets.empty() && now - last_sent >= keep_alive_after) {
      packets.push_back({chosen, STEP_KEEP_ALIVE});
    }
    return packets;
  }

  Path::Time Path::next() const {
    if (!answers.empty()) {
      return Time {};
    }
    if (current != State::open) {
      return std::min(next_probe, deadline);
    }
    const auto next = std::min({last_sent + keep_alive_after, last_heard + silent_after, Time {last_used + idle_after}});
    return !host && !confirmed ? std::min(next, next_probe) : next;
  }

  std::array<std::uint8_t, 20> stun_request(const StunId &id) {
    std::array<std::uint8_t, 20> request {0, 1};  // Binding, without attributes
    write_number(request.data() + 4, stun_cookie, 4);
    std::copy(id.begin(), id.end(), request.begin() + 8);
    return request;
  }

  std::optional<Address> stun_answer(const std::uint8_t *data, std::size_t size, const StunId &id) {
    if (size < 20 || read_number(data, 2) != 0x0101 || read_number(data + 2, 2) != size - 20 || read_number(data + 4, 4) != stun_cookie || !std::equal(id.begin(), id.end(), data + 8)) {
      return std::nullopt;
    }
    for (std::size_t at = 20; size - at >= 4;) {
      const auto type = read_number(data + at, 2);
      const auto length = std::size_t(read_number(data + at + 2, 2));
      const auto *value = data + at + 4;
      if (length > size - at - 4) {
        return std::nullopt;
      }
      if (type == 0x0020 && length >= 8) {  // XOR-MAPPED-ADDRESS
        const std::size_t bytes = value[1] == 1 ? 4 : value[1] == 2 ? 16 : 0;
        if (bytes == 0 || length != 4 + bytes) {
          return std::nullopt;
        }
        std::array<std::uint8_t, 16> ip {};
        for (std::size_t i = 0; i < bytes; i++) {
          ip[i] = value[4 + i] ^ data[4 + i];  // the cookie, then the id
        }
        char text[INET6_ADDRSTRLEN] {};
        inet_ntop(bytes == 4 ? AF_INET : AF_INET6, ip.data(), text, sizeof(text));
        return Address {text, std::uint16_t(read_number(value + 2, 2) ^ (stun_cookie >> 16))};
      }
      const auto padded = (length + 3) / 4 * 4;
      if (padded > size - at - 4) {
        return std::nullopt;
      }
      at += 4 + padded;
    }
    return std::nullopt;
  }
}  // namespace tunnel
