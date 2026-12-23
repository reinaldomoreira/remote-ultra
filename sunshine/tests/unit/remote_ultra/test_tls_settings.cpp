/**
 * @file tests/unit/remote_ultra/test_tls_settings.cpp
 * @brief Tests for src/remote_ultra/tls_settings.h.
 */
#if defined(_WIN32) || defined(__APPLE__)
  // test includes
  #include "../../tests_common.h"

  // standard includes
  #include <cstdlib>
  #include <filesystem>
  #include <fstream>

  // lib includes
  #include <openssl/evp.h>

  // local includes
  #include "src/remote_ultra/tls_settings.h"

namespace {
  constexpr auto variable = "OPENSSL_CONF";

  void set_variable(const std::string &value) {
  #ifdef _WIN32
    ASSERT_EQ(_putenv_s(variable, value.c_str()), 0);
  #else
    ASSERT_EQ(value.empty() ? unsetenv(variable) : setenv(variable, value.c_str(), 1), 0);
  #endif
  }

  int exit_code_of_first_use() {
    return EVP_CIPHER_fetch(nullptr, "AES-128-GCM", nullptr) ? 0 : 1;
  }

  class TlsSettingsTest: public testing::Test {
  protected:
    void SetUp() override {
      // Runs the program again from its start, because the library reads its settings once per process
      GTEST_FLAG_SET(death_test_style, "threadsafe");
      std::ofstream(file_) << "openssl_conf = init\n[init]\nproviders = providers\n[providers]\nmissing = missing\n"
                              "[missing]\nactivate = 1\nmodule = missing\n";
      set_variable(file_.string());
    }

    void TearDown() override {
      set_variable(saved_variable_);
      std::filesystem::remove(file_);
      GTEST_FLAG_SET(death_test_style, saved_style_);
    }

  private:
    std::filesystem::path file_ = std::filesystem::temp_directory_path() / "remote_ultra_test_tls_settings.cnf";
    std::string saved_variable_ = std::getenv(variable) ? std::getenv(variable) : "";
    std::string saved_style_ = GTEST_FLAG_GET(death_test_style);
  };
}  // namespace

TEST_F(TlsSettingsTest, SettingsFileHasAnEffectByDefault) {
  EXPECT_EXIT(std::_Exit(exit_code_of_first_use()), testing::ExitedWithCode(1), "");
}

TEST_F(TlsSettingsTest, SettingsFileHasNoEffectWithBuiltinSettings) {
  EXPECT_EXIT(
    {
      remote_ultra::tls_settings::use_builtin();
      std::_Exit(exit_code_of_first_use());
    },
    testing::ExitedWithCode(0),
    ""
  );
}
#endif
