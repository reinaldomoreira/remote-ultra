/**
 * @file tests/unit/remote_ultra/test_files.cpp
 * @brief Test src/remote_ultra/files.cpp over HTTPS, in a folder of its own and without a real clipboard.
 */
// test includes
#include "https_test.h"

// standard includes
#include <algorithm>
#include <iterator>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include <src/config.h>
#include <src/remote_ultra/access.h>
#include <src/remote_ultra/files.h>
#include <src/remote_ultra/stream_access.h>
#include <src/utility.h>

namespace {
  using namespace std::literals;
  using namespace remote_ultra::files;
  namespace fs = std::filesystem;
  namespace stream_access = remote_ultra::stream_access;

  const std::string id(64, 'a');  ///< Identity of the file most tests send.

  /**
   * @brief Response as a client sees it.
   */
  struct answer_t {
    std::string status;  ///< Status, empty when the connection failed.
    std::string stored;  ///< Bytes stored.
    std::string name;  ///< Final name, still percent-encoded.
    std::string body;  ///< Content.
  };

  /**
   * @brief What a client says about the file it sends.
   */
  struct sent_t {
    std::string name = "a.txt";  ///< Percent-encoded name.
    std::string size = "6";  ///< Size.
    std::string offset = "0";  ///< Offset.
    std::string file_id = id;  ///< Identity.
  };

  /**
   * @brief Read a whole file.
   * @param path File to read.
   * @return Its content.
   */
  std::string content(const fs::path &path) {
    std::ifstream file {path, std::ios::binary};
    return {std::istreambuf_iterator<char> {file}, {}};
  }

  /**
   * @brief Files behind an HTTPS server, for a user whose folder and clipboard belong to the test.
   */
  struct FilesTest: HttpsTest {
    std::shared_ptr<void> mount_on(server_t &server) override {
      root = fs::path {SUNSHINE_TEST_BIN_DIR} / ("files-" + uuid_util::uuid_t::generate().string());
      folder = root / "Downloads";
      fs::create_directories(folder);
      return mount(server, {
                             [this](const auto &action) {
                               if (signed_in) {
                                 is_user = true;
                                 action();
                                 is_user = false;
                               }
                               return signed_in;
                             },
                             [this]() {
                               EXPECT_TRUE(is_user);
                               return folder;
                             },
                             [this]() {
                               ++clipboard_reads;
                               on_read();
                               return clipboard;
                             },
                             [this](const auto &) {
                               return available;
                             },
                             [this]() {
                               ++waits;
                               on_wait();
                             },
                           });
    }

    void TearDown() override {
      HttpsTest::TearDown();
      std::error_code ec;
      fs::remove_all(root, ec);
    }

    /**
     * @brief Send a request and wait for the answer.
     * @param method HTTP method.
     * @param query Query string with its question mark.
     * @param body Content to send.
     * @param headers Headers to send besides the token.
     * @return The answer.
     */
    answer_t ask(const std::string &method, const std::string &query, std::string_view body, SimpleWeb::CaseInsensitiveMultimap headers) {
      answer_t answer;
      bool done = false;
      headers.emplace("X-Remote-Ultra-Session", token);
      client_for(token).request(method, "/remote-ultra/files" + query, body, headers, [&answer, &done](auto response, const auto &ec) {
        done = true;
        if (ec) {
          return;
        }
        const auto header = [&response](const char *name) {
          const auto found = response->header.find(name);
          return found == response->header.end() ? ""s : found->second;
        };
        answer = {response->status_code.substr(0, 3), header("X-Remote-Ultra-Files"), header("X-Remote-Ultra-File-Name"), response->content.string()};
      });
      run_until([&done]() {
        return done;
      });
      return answer;
    }

    /**
     * @brief Send a piece of a file.
     * @param body The piece.
     * @param sent What is said about the file.
     * @return The answer.
     */
    answer_t post(std::string_view body, const sent_t &sent) {
      return ask("POST", "", body, {
                                     {"X-Remote-Ultra-File-Id", sent.file_id},
                                     {"X-Remote-Ultra-File-Name", sent.name},
                                     {"X-Remote-Ultra-File-Size", sent.size},
                                     {"X-Remote-Ultra-File-Offset", sent.offset},
                                   });
    }

    /**
     * @brief Ask for the list or for a piece of a file.
     * @param query Query string with its question mark.
     * @return The answer.
     */
    answer_t get(const std::string &query = {}) {
      return ask("GET", query, "", {});
    }

    /**
     * @brief Ask for the list and read it.
     * @return The list.
     */
    nlohmann::json list() {
      return nlohmann::json::parse(get().body);
    }

    /**
     * @brief Ask for the first file of an offer.
     * @param offer Offer.
     * @param offset Position in the file.
     * @return The answer.
     */
    answer_t fetch(const std::string &offer, std::size_t offset = 0) {
      return get(std::format("?offer={}&index=0&offset={}", offer, offset));
    }

    /**
     * @brief Copy a new file on the fake host.
     * @param text Its content.
     * @return Its path.
     */
    fs::path copy_file(std::string_view text) {
      const auto path = root / "copied.txt";
      std::ofstream {path, std::ios::binary} << text;
      clipboard = {path};
      return path;
    }

    /**
     * @brief List what is in the Downloads folder.
     * @return Names in order.
     */
    std::vector<std::string> received() const {
      std::vector<std::string> names;
      for (const auto &entry : fs::directory_iterator {folder}) {
        names.push_back(entry.path().filename().string());
      }
      std::ranges::sort(names);
      return names;
    }

    /**
     * @brief Start a stream.
     * @param key First byte of its key.
     * @param name Its client.
     */
    void start_stream(std::uint8_t key, const std::string &name) {
      const crypto::aes_t rikey(16, key);
      token = stream_access::session_token(rikey);
      owners[token] = name;
      stream = stream_access::track([this]() {
        return running && (checks_left < 0 || (checks_left > 0 && checks_left--));
      },
                                    rikey,
                                    cert_of(name));
    }

    void SetUp() override {
      HttpsTest::SetUp();
      start_stream(1, "a");
    }

    fs::path root;  ///< Folder of the test.
    fs::path folder;  ///< Downloads folder of the user.
    std::optional<std::vector<fs::path>> clipboard = std::vector<fs::path> {};  ///< Files copied on the host.
    std::function<void()> on_read = []() {
    };  ///< Called while the clipboard is read.
    int clipboard_reads = 0;  ///< Times the clipboard was read.
    std::function<void()> on_wait = []() {
    };  ///< Called before another try to name a file.
    int waits = 0;  ///< Times the host waited to name a file.
    std::uintmax_t available = 2 * min_free;  ///< Bytes free on the disk.
    bool signed_in = true;  ///< Whether a user is signed in.
    bool is_user = false;  ///< Whether the user's rights are in use.
    bool running = true;  ///< Whether the stream is running.
    int checks_left = -1;  ///< Times the stream still says that it runs; negative for no limit.
    std::string token;  ///< Token of the requests.
    std::shared_ptr<void> stream;  ///< Access of the stream.
  };
}  // namespace

/**
 * @brief Name sent by a client, with what becomes of it.
 */
struct name_t {
  const char *title;  ///< Name of the case.
  std::string_view sent;  ///< Name as sent.
  std::optional<std::string> clean;  ///< Expected name, or nothing when it is refused.
};

struct FileNameTest: testing::TestWithParam<name_t> {};

TEST_P(FileNameTest, IsMadeSafeOrRefused) {
  EXPECT_EQ(clean_name(GetParam().sent), GetParam().clean);
}

INSTANTIATE_TEST_SUITE_P(
  Names,
  FileNameTest,
  testing::Values(
    name_t {"Plain", "a b (1).tar.gz", "a b (1).tar.gz"},
    name_t {"Accents", "a\u00e7\u00e3o \u65e5\u672c \U0001F600.txt", "a\u00e7\u00e3o \u65e5\u672c \U0001F600.txt"},
    name_t {"Hidden", ".profile", ".profile"},
    name_t {"UnixPath", "../../etc/passwd", "passwd"},
    name_t {"WindowsPath", "C:\\Windows\\a.dll", "a.dll"},
    name_t {"MixedPath", "..\\../a", "a"},
    name_t {"OnlyAPath", "a/", std::nullopt},
    name_t {"Empty", "", std::nullopt},
    name_t {"Dot", ".", std::nullopt},
    name_t {"Parent", "..", std::nullopt},
    name_t {"ParentOfAPath", "a/..", std::nullopt},
    name_t {"Drive", "C:a", std::nullopt},
    name_t {"AlternateStream", "a.txt:Zone.Identifier", std::nullopt},
    name_t {"Wildcard", "a*", std::nullopt},
    name_t {"Question", "a?", std::nullopt},
    name_t {"Quote", "a\"b", std::nullopt},
    name_t {"Pipe", "a|b", std::nullopt},
    name_t {"Less", "a<b", std::nullopt},
    name_t {"Greater", "a>b", std::nullopt},
    name_t {"Nul", "a\0.txt"sv, std::nullopt},
    name_t {"NewLine", "a\nb", std::nullopt},
    name_t {"Delete", "a\x7f", std::nullopt},
    name_t {"C1Control", "a\u0085b", std::nullopt},
    name_t {"TrailingDot", "a.exe.", std::nullopt},
    name_t {"TrailingSpace", "a.exe ", std::nullopt},
    name_t {"Device", "CON", std::nullopt},
    name_t {"DeviceInLowercase", "nul.txt", std::nullopt},
    name_t {"DeviceWithTwoExtensions", "Aux.tar.gz", std::nullopt},
    name_t {"DeviceWithASpace", "con .txt", std::nullopt},
    name_t {"Port", "com1.txt", std::nullopt},
    name_t {"PortWithASuperscript", "LPT\u00b9", std::nullopt},
    name_t {"ConsoleInput", "conin$", std::nullopt},
    name_t {"NotADevice", "console.txt", "console.txt"},
    name_t {"NotAPort", "com10.txt", "com10.txt"},
    name_t {"Override", "a\u202egpj.exe", "agpj.exe"},
    name_t {"Isolate", "\u2066a\u2069", "a"},
    name_t {"OnlyOverrides", "\u202e\u200f", std::nullopt},
    name_t {"DotBehindAnOverride", "a.\u202e", std::nullopt},
    name_t {"DeviceBehindAnOverride", "N\u200eUL", std::nullopt},
    name_t {"UnfinishedFile", "a.RU-Part", std::nullopt},
    name_t {"TruncatedText", "a\xc3", std::nullopt},
    name_t {"LoneContinuation",
            "\x80"
            "a",
            std::nullopt},
    name_t {"OverlongSlash",
            "..\xc0\xaf"
            "a",
            std::nullopt},
    name_t {"Surrogate", "\xed\xa0\x80", std::nullopt},
    name_t {"BeyondUnicode", "\xf4\x90\x80\x80", std::nullopt},
    name_t {"InvalidByte", "\xff", std::nullopt}
  ),
  [](const auto &info) {
    return info.param.title;
  }
);

TEST(FileNameLengthTest, LongestIsKept) {
  const std::string longest(max_name, 'a');
  EXPECT_EQ(clean_name(longest), longest);
}

TEST(FileNameLengthTest, LongerIsRefused) {
  EXPECT_EQ(clean_name(std::string(max_name + 1, 'a')), std::nullopt);
}

TEST(FileRoomTest, KeepsTheReserve) {
  EXPECT_TRUE(has_room(min_free + 5, 5));
  EXPECT_FALSE(has_room(min_free + 5, 6));
  EXPECT_FALSE(has_room(min_free - 1, 0));
  EXPECT_FALSE(has_room(min_free, std::numeric_limits<std::uintmax_t>::max()));
}

TEST_F(FilesTest, UnknownTokenIsForbidden) {
  token = stream_access::session_token(crypto::aes_t(16, 2));
  const auto answer = post("abcdef", {});
  EXPECT_EQ(answer.status, "403");
  EXPECT_FALSE(answer.stored.empty());
  EXPECT_TRUE(received().empty());
}

TEST_F(FilesTest, StreamThatIsNotRunningIsForbidden) {
  running = false;
  EXPECT_EQ(get().status, "403");
  EXPECT_EQ(clipboard_reads, 0);
}

TEST_F(FilesTest, StreamThatEndsWhileTheListIsMadeIsForbidden) {
  copy_file("abc");
  on_read = [this]() {
    stream.reset();
  };
  const auto answer = get();
  EXPECT_EQ(answer.status, "403");
  EXPECT_TRUE(answer.body.empty());
}

TEST_F(FilesTest, FileArrivesInPieces) {
  const auto first = post("abc", {});
  EXPECT_EQ(first.status, "200");
  EXPECT_EQ(first.stored, "3");
  const auto second = post("def", {.offset = "3"});
  EXPECT_EQ(second.status, "201");
  EXPECT_EQ(second.name, "a.txt");
  EXPECT_EQ(received(), std::vector {"a.txt"s});
  EXPECT_EQ(content(folder / "a.txt"), "abcdef");
}

TEST_F(FilesTest, FinalNameIsPercentEncoded) {
  EXPECT_EQ(post("abcdef", {.name = "..%2Fa%20%C3%A7"}).name, "a%20%C3%A7");
}

TEST_F(FilesTest, LargestPieceIsStored) {
  const std::string piece(max_chunk, 'x');
  EXPECT_EQ(post(piece, {.size = std::to_string(max_chunk)}).status, "201");
  EXPECT_EQ(content(folder / "a.txt"), piece);
}

TEST_F(FilesTest, LargerPieceIsRefused) {
  EXPECT_EQ(post(std::string(max_chunk + 1, 'x'), {.size = "9999999"}).status, "413");
  EXPECT_TRUE(received().empty());
}

TEST_F(FilesTest, EmptyFileIsFinishedAtOnce) {
  EXPECT_EQ(post("", {.size = "0"}).status, "201");
  EXPECT_TRUE(content(folder / "a.txt").empty());
}

TEST_F(FilesTest, QuestionBeforeTheFirstPieceStoresNothing) {
  const auto answer = post("", {});
  EXPECT_EQ(answer.status, "200");
  EXPECT_EQ(answer.stored, "0");
  EXPECT_TRUE(received().empty());
}

TEST_F(FilesTest, AnotherStreamOfTheClientResumes) {
  post("abc", {});
  stream.reset();
  start_stream(2, "a");
  const auto answer = post("", {});
  EXPECT_EQ(answer.status, "200");
  EXPECT_EQ(answer.stored, "3");
  EXPECT_EQ(post("def", {.offset = "3"}).status, "201");
  EXPECT_EQ(content(folder / "a.txt"), "abcdef");
}

TEST_F(FilesTest, WrongOffsetTellsTheRightOne) {
  post("abc", {});
  for (const auto *const offset : {"0", "2", "4"}) {
    const auto answer = post("def", {.offset = offset});
    EXPECT_EQ(answer.status, "409") << offset;
    EXPECT_EQ(answer.stored, "3") << offset;
  }
}

TEST_F(FilesTest, MoreThanTheDeclaredSizeIsRefused) {
  post("abc", {});
  EXPECT_EQ(post("defg", {.offset = "3"}).status, "400");
  EXPECT_EQ(post("", {.size = "2"}).status, "400");
  EXPECT_EQ(post("", {}).stored, "3");
}

TEST_F(FilesTest, ClientsWithOneIdGetSeparateFiles) {
  post("abc", {});
  stream.reset();
  start_stream(2, "b");
  EXPECT_EQ(post("", {}).stored, "0");
  EXPECT_EQ(post("uvwxyz", {}).status, "201");
  EXPECT_EQ(content(folder / "a.txt"), "uvwxyz");
}

TEST_F(FilesTest, ClientThatLosesAccessCannotContinueAndLeavesNothing) {
  copy_file("abc");
  const std::string offer = list()["offer"];
  post("abc", {});
  ASSERT_EQ(received().size(), 1);
  const auto restore = util::fail_guard([]() {
    config::input.keyboard = true;
  });
  config::input.keyboard = false;
  EXPECT_EQ(fetch(offer).status, "403");
  EXPECT_EQ(post("def", {.offset = "3"}).status, "403");
  EXPECT_TRUE(received().empty());
}

TEST_F(FilesTest, LimitedGuestsNeitherSendNorListNorFetch) {
  using remote_ultra::access::level_e;
  copy_file("abc");
  const std::string offer = list()["offer"];
  clipboard_reads = 0;
  for (const auto level : {level_e::view, level_e::gamepad}) {
    remote_ultra::access::sync({{cert_of("a"), "", "", true, {level}}});
    EXPECT_EQ(post("abcdef", {}).status, "403");
    EXPECT_EQ(ask("GET", "", "", {}).status, "403");
    EXPECT_EQ(fetch(offer).status, "403");
  }
  EXPECT_EQ(clipboard_reads, 0);
  EXPECT_TRUE(received().empty());
}

TEST_F(FilesTest, LoweredAccessStopsATransferAndLeavesNothing) {
  post("abc", {});
  ASSERT_EQ(received().size(), 1);
  remote_ultra::access::sync({{cert_of("a"), "", "", true, {remote_ultra::access::level_e::view}}});
  EXPECT_EQ(post("def", {.offset = "3"}).status, "403");
  EXPECT_TRUE(received().empty());
}

TEST_F(FilesTest, TokenOfAnotherClientIsAnsweredAsAWrongOne) {
  copy_file("abc");
  const std::string offer = list()["offer"];
  post("abc", {});
  const auto kept = received();
  clipboard_reads = 0;
  sender = "b";
  const auto stolen = token;
  const auto answers = [&](const std::string &used) {
    token = used;
    std::string all;
    for (const auto &answer : {post("def", {.offset = "3"}), get(), fetch(offer)}) {
      all += answer.status + '/' + answer.stored + '/' + answer.name + '/' + answer.body + ' ';
    }
    return all;
  };
  const auto refused = answers(stolen);
  EXPECT_EQ(refused, "403/0// 403/0// 403/0// ");
  EXPECT_EQ(refused, answers(stream_access::session_token(crypto::aes_t(16, 9))));
  EXPECT_EQ(clipboard_reads, 0);
  EXPECT_EQ(received(), kept);
}

TEST_F(FilesTest, UnfinishedFileOutlivesItsStream) {
  post("abc", {});
  running = false;
  EXPECT_EQ(post("def", {.offset = "3"}).status, "403");
  EXPECT_EQ(received().size(), 1);
}

TEST_F(FilesTest, UnfinishedFileOutlivesAStreamThatEndsDuringTheCheck) {
  post("abc", {});
  checks_left = 1;
  EXPECT_EQ(post("def", {.offset = "3"}).status, "403");
  EXPECT_EQ(received().size(), 1);
}

TEST_F(FilesTest, FileThatExistsIsKept) {
  std::ofstream {folder / "a.txt"} << "mine";
  fs::create_directory(folder / "a (1).txt");
  EXPECT_EQ(post("abcdef", {}).name, "a%20%282%29.txt");
  EXPECT_EQ(content(folder / "a.txt"), "mine");
  EXPECT_EQ(content(folder / "a (2).txt"), "abcdef");
}

TEST_F(FilesTest, CopyOfAHiddenFileKeepsItsName) {
  std::ofstream {folder / ".profile"} << "mine";
  EXPECT_EQ(post("abcdef", {.name = ".profile"}).name, ".profile%20%281%29");
}

#ifdef _WIN32  // Others rename a file that is open.
TEST_F(FilesTest, FileThatAnotherProgramReadsForAMomentGetsItsName) {
  post("abc", {});
  std::ifstream reader {folder / received().at(0)};
  ASSERT_TRUE(reader.is_open());
  on_wait = [this, &reader]() {
    if (waits == 2) {
      reader.close();
    }
  };
  EXPECT_EQ(post("def", {.offset = "3"}).status, "201");
  EXPECT_EQ(waits, 2);
  EXPECT_EQ(received(), std::vector {"a.txt"s});
  EXPECT_EQ(content(folder / "a.txt"), "abcdef");
}

TEST_F(FilesTest, NameTakenDuringTheWaitIsLeftToItsFile) {
  post("abc", {});
  std::ifstream reader {folder / received().at(0)};
  ASSERT_TRUE(reader.is_open());
  on_wait = [this, &reader]() {
    std::ofstream {folder / "a.txt"} << "mine";
    reader.close();
  };
  EXPECT_EQ(post("def", {.offset = "3"}).name, "a%20%281%29.txt");
  EXPECT_EQ(content(folder / "a.txt"), "mine");
  EXPECT_EQ(content(folder / "a (1).txt"), "abcdef");
}

TEST_F(FilesTest, FileThatAnotherProgramKeepsOpenIsAnErrorAndStaysUnfinished) {
  post("abc", {});
  const auto part = received();
  std::ifstream reader {folder / part.at(0)};
  ASSERT_TRUE(reader.is_open());
  EXPECT_EQ(post("def", {.offset = "3"}).status, "500");
  EXPECT_EQ(waits, 19);
  EXPECT_EQ(received(), part);
}
#endif

#ifndef _WIN32  // Creating a link needs a privilege there.
TEST_F(FilesTest, LinkInPlaceOfTheFinalNameIsNotFollowed) {
  const auto target = root / "target";
  fs::create_symlink(target, folder / "a.txt");
  EXPECT_EQ(post("abcdef", {}).name, "a%20%281%29.txt");
  EXPECT_FALSE(fs::exists(target));
}

TEST_F(FilesTest, LinkInPlaceOfTheUnfinishedFileIsNotFollowed) {
  post("abc", {});
  const auto part = folder / received().at(0);
  const auto target = root / "target";
  fs::rename(part, target);
  fs::create_symlink(target, part);
  EXPECT_EQ(post("def", {.offset = "3"}).status, "500");
  EXPECT_EQ(content(target), "abc");
}
#endif

TEST_F(FilesTest, FullDiskIsReported) {
  available = min_free + 5;
  EXPECT_EQ(post("", {}).status, "507");
  EXPECT_EQ(post("abc", {}).status, "507");
  EXPECT_TRUE(received().empty());
}

TEST_F(FilesTest, FolderThatCannotBeWrittenIsAnError) {
  folder = root / "missing";
  EXPECT_EQ(post("abcdef", {}).status, "500");
  EXPECT_FALSE(fs::exists(folder));
}

TEST_F(FilesTest, NobodySignedInReceivesAndOffersNothing) {
  copy_file("abc");
  signed_in = false;
  EXPECT_EQ(post("abcdef", {}).status, "501");
  EXPECT_EQ(get().status, "501");
  EXPECT_TRUE(received().empty());
}

TEST_F(FilesTest, OldUnfinishedFilesAreRemovedByTheNextTransfer) {
  const auto old = fs::file_time_type::clock::now() - std::chrono::days {8};
  const auto write = [this](const std::string &name) {
    std::ofstream {folder / name} << "x";
    return folder / name;
  };
  const auto part = write("." + std::string(64, 'b') + ".ru-part");
  const auto fresh = write("." + std::string(64, 'c') + ".ru-part");
  const auto other = write(".notes.ru-part");
  fs::last_write_time(part, old);
  fs::last_write_time(other, old);
  post("", {});
  EXPECT_FALSE(fs::exists(part));
  EXPECT_TRUE(fs::exists(fresh));
  EXPECT_TRUE(fs::exists(other));
}

/**
 * @brief Description of a file that must be refused.
 */
struct bad_file_t {
  const char *title;  ///< Name of the case.
  sent_t sent;  ///< What is said about the file.
};

struct BadFileTest: FilesTest, testing::WithParamInterface<bad_file_t> {};

TEST_P(BadFileTest, IsRefused) {
  EXPECT_EQ(post("abcdef", GetParam().sent).status, "400");
  EXPECT_TRUE(received().empty());
}

INSTANTIATE_TEST_SUITE_P(
  Files,
  BadFileTest,
  testing::Values(
    bad_file_t {"BadName", {.name = "a%00.txt"}},
    bad_file_t {"BadEscape", {.name = "a%zz"}},
    bad_file_t {"NoName", {.name = ""}},
    bad_file_t {"NegativeSize", {.size = "-1"}},
    bad_file_t {"HugeSize", {.size = "9223372036854775808"}},
    bad_file_t {"OverflowingSize", {.size = "18446744073709551622"}},
    bad_file_t {"SizeWithText", {.size = "6x"}},
    bad_file_t {"NoOffset", {.offset = ""}},
    bad_file_t {"ShortId", {.file_id = "aa"}},
    bad_file_t {"IdWithAPath", {.file_id = "../" + std::string(61, 'a')}},
    bad_file_t {"IdInCapitals", {.file_id = std::string(64, 'A')}}
  ),
  [](const auto &info) {
    return info.param.title;
  }
);

TEST_F(FilesTest, CopiedFilesAreOffered) {
  const auto path = copy_file("abc");
  const auto offered = list();
  ASSERT_EQ(offered["files"].size(), 1);
  EXPECT_EQ(offered["files"][0]["name"], "copied.txt");
  EXPECT_EQ(offered["files"][0]["size"], 3);
  EXPECT_EQ(offered["files"][0]["id"].get<std::string>().size(), 64);
  EXPECT_FALSE(offered.dump().contains(root.filename().string()));
  const auto answer = fetch(offered["offer"], 1);
  EXPECT_EQ(answer.status, "200");
  EXPECT_EQ(answer.body, "bc");
}

TEST_F(FilesTest, IdFollowsTheContract) {
  const auto path = copy_file("abc");
  fs::last_write_time(path, fs::file_time_type::clock::from_sys(std::chrono::sys_seconds {1'700'000'000s}));
  // SHA-256 of "copied.txt", 0, "3", 0, "1700000000000".
  EXPECT_EQ(list()["files"][0]["id"], "036eaa75c6ef5d5b9e9af6b7a1ee4c7ac7670776ebb2e91bc2bb5d673cdcfe01");
}

TEST_F(FilesTest, IdOfAFileStaysTheSame) {
  copy_file("abc");
  EXPECT_EQ(list()["files"], list()["files"]);
}

TEST_F(FilesTest, FoldersAndMissingFilesAreLeftOut) {
  clipboard = {folder, root / "missing"};
  const auto offered = list();
  EXPECT_TRUE(offered["files"].empty());
  EXPECT_EQ(offered["folders"], 1);
}

TEST_F(FilesTest, TooManyCopiedFilesAreNotOffered) {
  clipboard = std::vector<fs::path>(max_copied + 1, folder / "missing");
  EXPECT_EQ(ask("GET", "", "", {}).status, "413");
}

TEST_F(FilesTest, HostWithoutAClipboardOffersNothingButReceives) {
  clipboard.reset();
  EXPECT_EQ(get().status, "501");
  EXPECT_EQ(post("abcdef", {}).status, "201");
}

TEST_F(FilesTest, LongFileIsSentInPieces) {
  const auto text = std::string(max_chunk, 'x') + "end";
  copy_file(text);
  const std::string offer = list()["offer"];
  EXPECT_EQ(fetch(offer).body.size(), max_chunk);
  EXPECT_EQ(fetch(offer, max_chunk).body, "end");
}

TEST_F(FilesTest, PieceIsNoLongerThanAskedFor) {
  copy_file("abcdef");
  const std::string query = "?offer=" + list()["offer"].get<std::string>() + "&index=0&offset=";
  EXPECT_EQ(get(query + "1&length=2").body, "bc");
  EXPECT_EQ(get(query + "4&length=262144").body, "ef");
}

TEST_F(FilesTest, UnknownOfferIsGoneWithoutReadingTheClipboard) {
  const auto answer = fetch("0");
  EXPECT_EQ(answer.status, "410");
  EXPECT_FALSE(answer.stored.empty());
  EXPECT_EQ(clipboard_reads, 0);
}

TEST_F(FilesTest, ChangedFileIsGone) {
  const auto path = copy_file("abc");
  const std::string offer = list()["offer"];
  fs::last_write_time(path, fs::last_write_time(path) + 1h);
  EXPECT_EQ(fetch(offer).status, "410");
}

TEST_F(FilesTest, RemovedFileIsGone) {
  const auto path = copy_file("abc");
  const std::string offer = list()["offer"];
  fs::remove(path);
  EXPECT_EQ(fetch(offer).status, "410");
}

TEST_F(FilesTest, LatestOffersAreKept) {
  copy_file("abc");
  const std::string first = list()["offer"];
  const std::string second = list()["offer"];
  for (std::size_t count = 0; count < max_offers - 1; ++count) {
    list();
  }
  EXPECT_EQ(fetch(first).status, "410");
  EXPECT_EQ(fetch(second).status, "200");
}

TEST_F(FilesTest, OffersEndWithTheirStream) {
  copy_file("abc");
  const std::string offer = list()["offer"];
  stream.reset();
  start_stream(1, "a");
  EXPECT_EQ(fetch(offer).status, "410");
}

TEST_F(FilesTest, OfferOfAnotherStreamIsGone) {
  copy_file("abc");
  const std::string offer = list()["offer"];
  const auto owner = std::move(stream);
  start_stream(2, "b");
  EXPECT_EQ(fetch(offer).status, "410");
}

TEST_F(FilesTest, BadRequestsForAnOfferAreRefused) {
  copy_file("abc");
  const std::string offer = list()["offer"];
  for (const auto *const query : {"&index=1&offset=0", "&index=-1&offset=0", "&index=0&offset=3", "&index=0", "&offset=0", "&index=0&offset=1x", "&index=0&offset=0&length=0", "&index=0&offset=0&length=262145", "&index=0&offset=0&length=", "&index=0&offset=0&length=-1"}) {
    EXPECT_EQ(get("?offer=" + offer + query).status, "400") << query;
  }
}

/**
 * @brief Host whose configuration leaves the feature out.
 */
struct FilesOffTest: FilesTest, testing::WithParamInterface<bool config::input_t::*> {
  std::shared_ptr<void> mount_on(server_t &server) override {
    const auto restore = util::fail_guard([]() {
      config::input.*GetParam() = true;
    });
    config::input.*GetParam() = false;
    server.default_resource["GET"] = [](auto response, auto) {
      response->write(SimpleWeb::StatusCode::client_error_not_found);
    };
    return FilesTest::mount_on(server);
  }
};

TEST_P(FilesOffTest, LooksLikeAHostWithoutTheFeature) {
  const auto answer = get();
  EXPECT_EQ(answer.status, "404");
  EXPECT_TRUE(answer.stored.empty());
}

INSTANTIATE_TEST_SUITE_P(
  Options,
  FilesOffTest,
  testing::Values(&config::input_t::file_transfer, &config::input_t::keyboard),
  [](const auto &info) {
    return info.param == &config::input_t::keyboard ? "Keyboard" : "FileTransfer";
  }
);
