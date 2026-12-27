#pragma once

#include "../../../tunnel/tunnel.h"

// Stands in for the library, with the same interface and no network: the tests decide what it finds
struct FakeTunnel
{
    tunnel::Config config;
    std::vector<tunnel::Address> peer; // what start() got
    tunnel::Key send {}, receive {};
    tunnel::State state = tunnel::State::waiting;
    tunnel::End end = tunnel::End::none;
    tunnel::Ports ports {};

    void change(tunnel::State state, tunnel::End end = tunnel::End::none);

    static std::vector<tunnel::Address> candidates; // of all
    static std::vector<tunnel::Address> stun; // of the last
    static int created;
    static FakeTunnel* last; // null once it is gone
};
