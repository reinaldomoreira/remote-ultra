/**
 * @file tests/unit/remote_ultra/test_connection_log.cpp
 * @brief Test src/remote_ultra/connection_log.cpp in a private directory.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <algorithm>
#include <fstream>
#include <iterator>

// local includes
#include <src/remote_ultra/connection_log.h>
#include <src/uuid.h>

namespace {
  using namespace remote_ultra::connection_log;
  using remote_ultra::access::level_e;
  namespace fs = std::filesystem;

  constexpr std::int64_t now = 1'800'000'000;  ///< UTC seconds used as the present.
  constexpr std::int64_t day = 24 * 60 * 60;  ///< Seconds in a day.

  /**
   * @brief Give each test an empty directory.
   */
  struct ConnectionLogTest: BaseTest {
    void SetUp() override {
      BaseTest::SetUp();
      directory = fs::path {SUNSHINE_TEST_BIN_DIR} / ("connections-" + uuid_util::uuid_t::generate().string());
      ASSERT_TRUE(fs::create_directory(directory));
      state_file = directory / "state.json";
      record = directory / "connections.jsonl";
    }

    void TearDown() override {
      std::error_code ec;
      fs::remove_all(directory, ec);
      BaseTest::TearDown();
    }

    /**
     * @brief Build an entry.
     * @param id Device.
     * @param time UTC seconds.
     * @return The entry.
     */
    static entry_t entry(const std::string &id, std::int64_t time = now) {
      return {time, event_e::connected, "Laptop", id, "192.0.2.1", level_e::view};
    }

    /**
     * @brief Read the raw file.
     * @return Its content.
     */
    std::string content() const {
      std::ifstream in {record, std::ios::binary};
      return {std::istreambuf_iterator<char> {in}, {}};
    }

    fs::path directory;  ///< Private directory.
    fs::path state_file;  ///< Path of the state file, which does not exist.
    fs::path record;  ///< Path of the record.
  };

  TEST_F(ConnectionLogTest, MissingFileReadsAsEmpty) {
    EXPECT_EQ(read(state_file, now), nlohmann::json::array());
  }

  TEST_F(ConnectionLogTest, EntriesAreReadInOrderWithEveryField) {
    add(state_file, {now, event_e::approved, "Laptop", "a", "", level_e::gamepad, 7200});
    add(state_file, {now + 5, event_e::ended, "Laptop", "a", "192.0.2.1", level_e::gamepad, 4});
    const auto expected = nlohmann::json::parse(R"([
      {"time": 1800000000, "event": "approved", "name": "Laptop", "id": "a", "address": "", "level": "gamepad", "duration": 7200},
      {"time": 1800000005, "event": "ended", "name": "Laptop", "id": "a", "address": "192.0.2.1", "level": "gamepad", "duration": 4}
    ])");
    EXPECT_EQ(read(state_file, now + 5), expected);
  }

  TEST_F(ConnectionLogTest, DeviceOverItsCapLosesOnlyItsOwnOldest) {
    add(state_file, entry("quiet", now - 1));
    auto line = read(state_file, now).at(0);
    line["id"] = "noisy";
    {
      std::ofstream out {record, std::ios::app | std::ios::binary};
      for (std::size_t i = 0; i < max_entries_per_device; ++i) {
        line["duration"] = i;
        out << line.dump() << '\n';
      }
    }
    add(state_file, entry("noisy"));

    const auto entries = read(state_file, now);
    ASSERT_EQ(entries.size(), max_entries_per_device + 1);
    EXPECT_EQ(entries.front().at("id"), "quiet");
    EXPECT_EQ(entries.at(1).at("duration"), 1);
    EXPECT_EQ(entries.back().at("time"), now);
  }

  TEST_F(ConnectionLogTest, EntriesOverTheMaximumAgeAreErased) {
    add(state_file, entry("old", now - day - max_age - 1));
    add(state_file, entry("limit", now - day - max_age));
    add(state_file, entry("yesterday", now - day));
    add(state_file, entry("new"));
    EXPECT_NE(content().find("\"limit\""), std::string::npos);
    EXPECT_EQ(content().find("\"old\""), std::string::npos);
  }

  TEST_F(ConnectionLogTest, WrongClockDoesNotEraseTheRecord) {
    add(state_file, entry("a", now - 2 * day));
    add(state_file, entry("wrong", now + 2 * max_age));
    add(state_file, entry("wrong", now + 2 * max_age + 60));
    add(state_file, entry("b"));
    const auto entries = read(state_file, now);
    ASSERT_EQ(entries.size(), 4);
    EXPECT_EQ(entries.front().at("id"), "a");
  }

  TEST_F(ConnectionLogTest, ConnectionsDoNotPushOutWhatTheOwnerDid) {
    auto approval = entry("a", now - 1);
    approval.event = event_e::approved;
    add(state_file, approval);
    add(state_file, entry("a"));
    const auto line = read(state_file, now).at(1).dump();
    {
      std::ofstream out {record, std::ios::app | std::ios::binary};
      for (std::size_t i = 0; i < max_entries_per_device; ++i) {
        out << line << '\n';
      }
    }
    add(state_file, entry("a"));

    const auto entries = read(state_file, now);
    ASSERT_EQ(entries.size(), max_entries_per_device + 1);
    EXPECT_EQ(entries.front().at("event"), "approved");
  }

  TEST_F(ConnectionLogTest, ReadingHidesEntriesThatAgedSinceTheLastWrite) {
    add(state_file, entry("a"));
    EXPECT_TRUE(read(state_file, now + max_age + 1).empty());
  }

  TEST_F(ConnectionLogTest, ControlCharactersStayInsideOneLine) {
    auto hostile = entry("a");
    hostile.name = "x\"}\r\n{\"time\":1\x1b[31m";
    add(state_file, hostile);
    const auto text = content();
    EXPECT_EQ(std::ranges::count(text, '\n'), 1);
    EXPECT_EQ(text.find('\r'), std::string::npos);
    EXPECT_EQ(text.find('\x1b'), std::string::npos);
    EXPECT_EQ(read(state_file, now).at(0).at("name"), hostile.name);
  }

  TEST_F(ConnectionLogTest, InvalidUtf8NameIsStillRecorded) {
    auto broken = entry("a");
    broken.name = "x\xFF";
    add(state_file, broken);
    EXPECT_EQ(read(state_file, now).at(0).at("name"), "x\xEF\xBF\xBD");
  }

  TEST_F(ConnectionLogTest, DamagedLinesAreSkipped) {
    add(state_file, entry("a"));
    std::ofstream {record, std::ios::app | std::ios::binary} << "{\"time\":\n[]\n{\"time\":\"soon\"}\n\n";
    add(state_file, entry("b"));
    const auto entries = read(state_file, now);
    ASSERT_EQ(entries.size(), 2);
    EXPECT_EQ(entries.at(0).at("id"), "a");
    EXPECT_EQ(entries.at(1).at("id"), "b");
  }

  TEST_F(ConnectionLogTest, FailedWriteKeepsTheRecord) {
    add(state_file, entry("a"));
    // A directory in the temporary file's place makes it impossible to open.
    ASSERT_TRUE(fs::create_directory(directory / "connections.jsonl.tmp"));
    add(state_file, entry("b"));
    const auto entries = read(state_file, now);
    ASSERT_EQ(entries.size(), 1);
    EXPECT_EQ(entries.at(0).at("id"), "a");
  }

#ifndef _WIN32
  TEST_F(ConnectionLogTest, RecordHasThePermissionsOfTheStateFile) {
    std::ofstream {state_file} << "{}";
    const auto owner_only = fs::perms::owner_read | fs::perms::owner_write;
    fs::permissions(state_file, owner_only);
    add(state_file, entry("a"));
    EXPECT_EQ(fs::status(record).permissions(), owner_only);
  }
#endif
}  // namespace
