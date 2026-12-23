/**
 * @file tests/tests_environment.h
 * @brief Declarations for SunshineEnvironment.
 */
#pragma once

// test includes
#include "tests_common.h"

struct SunshineEnvironment: testing::Environment {
  void SetUp() override {
    mail::man = std::make_shared<safe::mail_raw_t>();
    // A "threadsafe" death test runs this again in a child, which would rotate the log away from its parent.
    // InDeathTestChild() does not know yet: the fixture has not set the style.
    deinit_log = logging::init(0, GTEST_FLAG_GET(internal_run_death_test).empty() ? "test_sunshine.log" : "test_sunshine_child.log");
  }

  void TearDown() override {
    deinit_log = {};
    mail::man = {};
  }

  std::unique_ptr<logging::deinit_t> deinit_log;
};
