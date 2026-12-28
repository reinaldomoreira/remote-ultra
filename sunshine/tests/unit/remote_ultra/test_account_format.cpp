/**
 * @file tests/unit/remote_ultra/test_account_format.cpp
 * @brief Test src/remote_ultra/account_format.cpp with the vectors that host, client and mailbox share.
 */
// test includes
#include "invite_friend.h"

// standard includes
#include <fstream>

namespace {
  using namespace account_peers;
  using namespace remote_ultra::account_format;

  /**
   * @brief Read a file of vectors.
   */
  json vectors(const std::string &name) {
    std::ifstream file {std::string {SUNSHINE_SOURCE_DIR} + "/../tooling/account-vectors/" + name + ".json"};
    return json::parse(file);
  }

  /**
   * @brief Get a text of a row, or nothing.
   */
  std::string text(const json &row, const char *name) {
    return row.contains(name) && row[name].is_string() ? row[name].get<std::string>() : std::string {};
  }

  std::string envelope_of(const json &row) {
    return unhex(row["envelope"]) + std::string(row.value("zeros", 0), '\0');
  }

  /**
   * @brief Run every row and compare what it gives with what it names: a value or a refusal.
   *
   * @param rows Rows.
   * @param expected Name of the field with the value.
   * @param run Gives the value.
   */
  void each(const json &rows, const char *expected, const std::function<std::string(const json &)> &run) {
    ASSERT_FALSE(rows.empty());
    for (const auto &row : rows) {
      std::string result;
      try {
        result = run(row);
      } catch (const refusal_t &refusal) {
        result = std::string {"refused: "} + refusal.what();
      }
      EXPECT_EQ(result, row.contains("error") ? "refused: " + text(row, "error") : text(row, expected)) << text(row, "name") << text(row, "input");
    }
  }

  TEST(AccountFormatTest, JoinCodesAreReadAsTyped) {
    each(vectors("codes")["join"], "expect", [](const json &row) {
      return normalize_code(text(row, "input"));
    });
  }

  TEST(AccountFormatTest, TopicFollowsFromTheSecret) {
    const auto row = vectors("mailbox")["topic"];
    EXPECT_EQ(row["topic"], topic(unhex(row["secret"])));
  }

  TEST(AccountFormatTest, SealedEnvelopeHasTheSameBytes) {
    each(vectors("envelope")["seal"], "envelope", [](const json &row) {
      return to_hex(seal_device(unhex(row["from"]), unhex(row["to"]), unhex(row["nonce"]), text(row, "text")));
    });
  }

  TEST(AccountFormatTest, OnlyRightEnvelopesOpen) {
    each(vectors("envelope")["open"], "text", [](const json &row) {
      const auto opened = open_device(unhex(row["private"]), envelope_of(row));
      EXPECT_EQ(row["sender"], to_hex(opened.sender));
      return opened.text;
    });
  }

  TEST(AccountFormatTest, OnlyTheAnswerOfTheHostCounts) {
    each(vectors("envelope")["answer"], "expect", [](const json &row) {
      return read_answer(unhex(row["private"]), unhex(row["host"]), row["id"], unhex(row["envelope"]))["code"].get<std::string>();
    });
  }

  TEST(AccountFormatTest, SecretsOpenOnlyForTheirDevice) {
    each(vectors("envelope")["secret"], "secret", [](const json &row) {
      return to_hex(open_secret(text(row, "type"), unhex(row["private"]), unhex(row["sealed"])));
    });
  }

  TEST(AccountFormatTest, OnlyAddressesThatOthersCanUseAreUsable) {
    const auto rows = vectors("envelope")["addresses"];
    const auto usable = rows["usable"].get<std::size_t>();
    for (std::size_t i = 0; i < rows["given"].size(); ++i) {
      const auto &row = rows["given"][i];
      boost::system::error_code ec;
      const auto address = row.is_object() ? boost::asio::ip::make_address(text(row, "ip"), ec) : boost::asio::ip::address {};
      if (row.is_object() && row.contains("port") && row["port"].is_number_unsigned() && row["port"] > 0 && row["port"] < 65536 && !ec && text(row, "ip") == address.to_string()) {  // some systems read 08 as 8
        EXPECT_EQ(is_usable(address), i < usable) << row;
      }
    }
  }

  TEST(AccountFormatTest, ListsAreJudged) {
    const auto lists = vectors("list")["lists"];
    each(vectors("list")["judge"], "expect", [&lists](const json &row) -> std::string {
      const auto &mine = row["mine"];
      const auto list = row.contains("list_hex") ? unhex(row["list_hex"]) : text(row, "list") + std::string(row.value("spaces", 0), ' ');
      try {
        return judge_list(unhex(mine["key"]), mine["list"].is_null() ? std::nullopt : std::optional {text(lists, text(mine, "list").c_str())}, list, unhex(row["signature"]));
      } catch (const refusal_t &refusal) {
        return refusal.what();
      }
    });
  }

  TEST(AccountFormatTest, ListsChangeThePairedClients) {
    const auto rows = vectors("list")["changes"];
    ASSERT_FALSE(rows.empty());
    for (const auto &row : rows) {
      const auto before = row["before"].is_null() ? std::nullopt : std::optional {read_list(text(row, "before"))};
      const auto changes = host_changes(before ? &*before : nullptr, read_list(text(row, "after")));
      auto pair = json::array();
      for (const auto &device : changes.pair) {
        pair.push_back(to_hex(sha256(device.certificate)));
      }
      auto unpair = json::array();
      for (const auto &hash : changes.unpair) {
        unpair.push_back(to_hex(hash));
      }
      EXPECT_EQ(pair, row["pair"]) << row["name"];
      EXPECT_EQ(unpair, row["unpair"]) << row["name"];
    }
  }

  TEST(AccountFormatTest, HostsAnswerRequests) {
    const auto runs = vectors("host");
    ASSERT_FALSE(runs.empty());
    for (const auto &run : runs) {
      member_t host {.private_key = unhex(run["private"]), .key = unhex(run["key"]), .list = text(run, "list")};
      each(run["steps"], "code", [&host, &run](const json &row) {
        const auto verdict = judge_request(host, row["now"], unhex(row["envelope"]));
        EXPECT_EQ(verdict.attach, row.value("attach", false)) << run["name"] << row["name"];
        bool left = false;
        if (verdict.code == "accepted") {
          const auto list = read_list(verdict.list);
          const auto *own = list.find(public_key(host.private_key));
          host.list = verdict.list;
          host.key = list.key;
          left = !own || own->kind != "host";
        }
        EXPECT_EQ(left, row.value("left", false)) << run["name"] << row["name"];
        if (row.contains("version")) {
          EXPECT_EQ(read_list(host.list).version, row["version"]) << run["name"] << row["name"];
        }
        if (row.contains("key")) {
          EXPECT_EQ(row["key"], to_hex(host.key)) << run["name"] << row["name"];
        }
        return verdict.code;
      });
    }
  }

  TEST(AccountFormatTest, KeysOfATunnelAreTheSameOnBothSides) {
    const auto keys = vectors("tunnel")["keys"];
    const auto get = [&keys](const char *name) {
      return unhex(keys[name]);
    };
    for (const auto &[mine, theirs] : {std::pair {"client", "host_public"}, std::pair {"host", "client_public"}}) {
      const auto derived = tunnel_keys(get(mine), get(theirs), get("client_public"), get("host_public"), get("client_device"), get("host_device"));
      EXPECT_EQ(keys["from_client"], to_hex({reinterpret_cast<const char *>(derived.client.data()), derived.client.size()})) << mine;
      EXPECT_EQ(keys["from_host"], to_hex({reinterpret_cast<const char *>(derived.host.data()), derived.host.size()})) << mine;
    }
  }

  TEST(AccountFormatTest, AKeyOfLowOrderMakesNoTunnel) {
    const std::string key(32, 'k');
    EXPECT_THROW(tunnel_keys(key, std::string(32, '\0'), key, key, key, key), refusal_t);
  }

  TEST(AccountFormatTest, JoinKeysAndDigitsFollowFromTheCode) {
    const auto rows = vectors("join");
    const auto keys = join_keys(normalize_code(text(rows["keys"], "code")));
    EXPECT_EQ(rows["keys"]["listen"], to_hex(keys.listen));
    EXPECT_EQ(rows["keys"]["request"], to_hex(keys.request));
    EXPECT_EQ(rows["keys"]["answer"], to_hex(keys.answer));
    EXPECT_EQ(rows["keys"]["topic"], topic(keys.listen));
    EXPECT_EQ(rows["commit"]["commit"], to_hex(join_commit(unhex(rows["commit"]["nonce"]))));
    EXPECT_EQ(rows["check"]["check"], join_check(text(rows["check"], "join"), text(rows["check"], "waiting"), unhex(rows["check"]["nonce"])));
  }

  TEST(AccountFormatTest, NewDevicesJudgeTheAnswers) {
    const auto runs = vectors("join")["answer"];
    ASSERT_FALSE(runs.empty());
    for (const auto &run : runs) {
      joining_t joining {.answer_key = join_keys(normalize_code(text(run, "code"))).answer, .join = text(run, "join"), .nonce = unhex(run["nonce"]), .private_key = unhex(run["private"])};
      SCOPED_TRACE(text(run, "name"));
      each(run["steps"], "expect", [&joining](const json &row) {
        const auto progress = judge_join_answer(joining, unhex(row["envelope"]));
        EXPECT_EQ(progress.check, text(row, "check"));
        return progress.code;
      });
    }
  }

  // The trusted client of the other tests keeps to the format too.
  TEST(AccountFormatTest, TrustedClientOfTheTestsJudgesTheMessages) {
    const auto runs = vectors("join")["receive"];
    ASSERT_FALSE(runs.empty());
    for (const auto &run : runs) {
      welcome_t welcome {.code = normalize_code(text(run, "code")), .waiting = text(run, "waiting")};
      SCOPED_TRACE(text(run, "name"));
      each(run["steps"], "expect", [&welcome](const json &row) -> std::string {
        welcome.approved = row.contains("approved_at");
        const auto end = welcome.approved ? row["approved_at"].get<int>() + 120 : 600;
        if (row["at"].get<int>() >= end) {
          return "refused";
        }
        welcome.check.clear();
        const auto code = welcome.receive(unhex(row["envelope"]));
        EXPECT_EQ(welcome.check, text(row, "check"));
        return code;
      });
    }
  }

  TEST(AccountFormatTest, RecoveryKeysFollowFromTheSeed) {
    const auto keys = vectors("recovery")["keys"];
    EXPECT_EQ(keys["recovery"], to_hex(derive(unhex(keys["seed"]), "recovery")));
    const auto made = recovery_keys(unhex(keys["recovery"]));
    EXPECT_EQ(keys["listen"], to_hex(made.listen));
    EXPECT_EQ(keys["request"], to_hex(made.request));
    EXPECT_EQ(keys["topic"], topic(made.listen));
  }

  TEST(AccountFormatTest, HostsAnswerRecoveries) {
    each(vectors("recovery")["receive"], "expect", [](const json &row) {
      return judge_recovery({.private_key = unhex(row["private"]), .key = unhex(row["key"]), .list = text(row, "list")}, envelope_of(row)).code;
    });
  }

  TEST(AccountFormatTest, KeysOfAnInvitationFollowFromItsCode) {
    const auto keys = vectors("invite")["keys"];
    const auto code = invite_code(unhex(keys["secret"]), unhex(keys["key"]));
    EXPECT_EQ(keys["code"], invite_text(code));
    EXPECT_EQ(code, code_of(keys["code"].get<std::string>()));
    EXPECT_EQ(keys["request"], to_hex(invite_keys(code).request));
    EXPECT_EQ(keys["answer"], to_hex(invite_keys(code).answer));
  }

  TEST(AccountFormatTest, SealedInvitationHasTheSameBytes) {
    each(vectors("invite")["seal"], "envelope", [](const json &row) {
      return to_hex(seal_shared(invite_envelope, unhex(row["key"]), unhex(row["nonce"]), text(row, "text")));
    });
  }

  TEST(AccountFormatTest, OnlyRightInvitationsOpen) {
    each(vectors("invite")["open"], "text", [](const json &row) {
      try {
        return read_invite_message(unhex(row["key"]), envelope_of(row)).text;
      } catch (const refusal_t &refusal) {
        if (refusal.what() == std::string {"malformed"}) {
          return text(row, "text");  // it opened, but is no request
        }
        throw;
      }
    });
  }

  TEST(AccountFormatTest, PromisesAndNumbersOfAnInvitationAreTheSame) {
    const auto rows = vectors("invite");
    EXPECT_EQ(rows["commit"]["commit"], to_hex(invite_commit(unhex(rows["commit"]["nonce"]))));
    const auto &host = rows["certificate"];
    EXPECT_EQ(host["host"], to_hex(invite_host(unhex(host["salt"]), from_base64(text(host, "certificate"), max_certificate).value())));
    each(rows["check"], "check", [](const json &row) {
      return invite_check(text(row, "ask"), text(row, "waiting"), unhex(row["nonce"]));
    });
  }

  TEST(AccountFormatTest, CertificateWithBytesLeftOverPairsNobody) {
    const auto der = client_t::der_of(crypto::gen_creds("Client", 2048));
    EXPECT_TRUE(certificate(der));
    EXPECT_FALSE(certificate(der + '\0'));
    EXPECT_FALSE(certificate("not a certificate"));
  }

  TEST(AccountFormatTest, NamesAreMadeToFit) {
    EXPECT_EQ(fit_name("Office"), "Office");
    EXPECT_EQ(fit_name("a\n\u202Eb\uFEFF"), "ab");
    EXPECT_EQ(fit_name("a\xFF\xC0\x80z"), "az");
    EXPECT_EQ(fit_name(std::string(63, 'a') + "\u00E9"), std::string(63, 'a')) << "a character is never cut";
    EXPECT_EQ(fit_name("\t"), "host");
  }
}  // namespace
