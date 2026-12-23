/**
 * @file src/remote_ultra/state_file.h
 * @brief Writes the file with the paired devices and the web password so that no failure loses it.
 */
#pragma once

// standard includes
#include <mutex>
#include <string>

// lib includes
#include <boost/property_tree/ptree_fwd.hpp>

namespace remote_ultra::state_file {
  inline std::mutex mutex;  ///< Hold it from reading the file to writing it: the devices and the password are saved from different threads.

  /**
   * @brief Replace a file in one step, keeping its permissions and its owner. A link stays, and what it points to is replaced.
   * @details Where that is impossible, such as in a folder that cannot be written, the file is written in place.
   *
   * @param file File to write.
   * @param tree New content.
   * @throws std::exception When it could not be written.
   */
  void write(const std::string &file, const boost::property_tree::ptree &tree);
}  // namespace remote_ultra::state_file
