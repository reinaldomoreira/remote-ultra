/**
 * @file src/remote_ultra/linux/desktop_layout.h
 * @brief Keeps absolute input on target when the monitors of a Wayland session change during a stream.
 *
 * A capture reads the layout once, when it starts. Restarting every capture after each change would interrupt the
 * picture of streams whose own monitor did not change, so the input follows the layout instead.
 */
#pragma once

// standard includes
#include <map>
#include <string>

// local includes
#include "src/input.h"
#include "src/platform/common.h"

namespace remote_ultra::desktop_layout {
  /**
   * @brief The monitors of a session.
   */
  struct layout_t {
    platf::touch_port_t desktop {};  ///< Bounds of all monitors; no size while the layout is unknown.
    std::map<std::string, platf::touch_port_t, std::less<>> monitors;  ///< Place and size of each monitor by name.
  };

  /**
   * @brief Move a touch port to where its monitor is in a layout.
   *
   * @param port Touch port of a stream; left alone when its capture does not know the logical desktop.
   * @param layout Layout to follow.
   */
  void apply(input::touch_port_t &port, const layout_t &layout);

  /**
   * @brief Start watching the monitors of the Wayland session, if there is one.
   */
  void start();

  /**
   * @brief Move a touch port to where its monitor is now.
   *
   * @param port Touch port of a stream; left alone while the layout is unknown.
   */
  void follow(input::touch_port_t &port);

  /**
   * @brief Check whether a capture must start again to take the layout, for a capture whose picture does not show it.
   *
   * @param monitor Its monitor when it started; without a logical size if no compositor was reachable.
   * @param since revision() before the capture asked for the layout.
   * @return `true` once a compositor sends the missing layout, or when the monitor was turned.
   */
  bool outdated(const platf::touch_port_t &monitor, unsigned since);

  /**
   * @brief Set the current layout and count it, unless it is empty.
   *
   * @param layout The new layout; an empty one while no compositor runs.
   */
  void publish(layout_t layout);

  /**
   * @brief Count the layouts seen so far.
   *
   * @return A number that only a compositor can change, so a capture that waits for it does not restart without one.
   */
  unsigned revision();
}  // namespace remote_ultra::desktop_layout
