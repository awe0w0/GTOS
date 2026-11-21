// Copyright 2026 The Chromium Authors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <array>
#include <atomic>
#include <cstddef>
#include <thread>
#include <utility>

namespace {

template <size_t Index>
unsigned* Counter() {
    static thread_local unsigned value = 100 + Index;
    return &value;
}

template <size_t... Index>
auto Addresses(std::index_sequence<Index...>) {
    return std::array{Counter<Index>()...};
}

bool Initialize(std::array<unsigned*, 32>& addresses, unsigned seed) {
    // Grow across several emutls array allocation boundaries in this thread.
    unsigned* first = Counter<0>();
    addresses = Addresses(std::make_index_sequence<32>{});
    if (addresses.front() != first) return false;
    for (size_t i = 0; i < addresses.size(); ++i) {
        if (*addresses[i] != 100 + i) return false;
        *addresses[i] = seed + i;
    }
    return true;
}

bool CheckHits(const std::array<unsigned*, 32>& addresses, unsigned seed) {
    for (unsigned sample = 0; sample < 16; ++sample) {
        const auto current = Addresses(std::make_index_sequence<32>{});
        if (current != addresses) return false;
        for (size_t i = 0; i < current.size(); ++i) {
            if (*current[i] != seed + i) return false;
        }
        std::this_thread::yield();
    }
    return true;
}

}  // namespace

int TestContentEmutls() {
    unsigned* root = Counter<0>();
    if (*root != 100) return 176;
    *root = 900;
    for (unsigned iteration = 0; iteration < 3; ++iteration) {
        std::atomic<unsigned> initialized{0};
        bool first_ok = false, second_ok = false;
        auto run = [&](unsigned seed, bool* ok) {
            std::array<unsigned*, 32> addresses{};
            const bool fresh = Initialize(addresses, seed);
            initialized.fetch_add(1, std::memory_order_release);
            while (initialized.load(std::memory_order_acquire) != 2)
                std::this_thread::yield();
            *ok = fresh && CheckHits(addresses, seed);
        };
        std::thread first(run, 200, &first_ok);
        std::thread second(run, 500, &second_ok);
        first.join();
        second.join();
        if (!first_ok || !second_ok || Counter<0>() != root || *root != 900)
            return 177;
    }
    return 0;
}
