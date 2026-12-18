// Unit test for eb::BoundedQueue (eb_engine). Needs no camera and no display.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

#include "eb_engine/bounded_queue.h"
#include "eb_engine/version.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::cerr << "FAIL " << __FILE__ << ':' << __LINE__ << ": " #cond << '\n';    \
            ++g_failures;                                                                 \
        }                                                                                 \
    } while (0)

void test_fifo_order() {
    eb::BoundedQueue<int> q(4);
    CHECK(q.capacity() == 4);
    CHECK(!q.try_pop().has_value());
    CHECK(q.push(1));
    CHECK(q.push(2));
    CHECK(q.push(3));
    CHECK(q.size() == 3);
    CHECK(q.try_pop() == 1);
    CHECK(q.try_pop() == 2);
    CHECK(q.try_pop() == 3);
    CHECK(!q.try_pop().has_value());
    CHECK(q.dropped() == 0);
}

void test_full_queue_drops_oldest() {
    eb::BoundedQueue<int> q(2);
    CHECK(q.push(1));
    CHECK(q.push(2));
    CHECK(!q.push(3)); // drops 1
    CHECK(!q.push(4)); // drops 2
    CHECK(q.size() == 2);
    CHECK(q.dropped() == 2);
    CHECK(q.try_pop() == 3);
    CHECK(q.try_pop() == 4);
}

void test_move_only_items() {
    eb::BoundedQueue<std::unique_ptr<int>> q(1);
    q.push(std::make_unique<int>(7));
    auto item = q.try_pop();
    CHECK(item.has_value() && *item && **item == 7);
}

void test_clear_and_zero_capacity() {
    eb::BoundedQueue<int> q(3);
    q.push(1);
    q.push(2);
    q.clear();
    CHECK(q.size() == 0);
    bool threw = false;
    try {
        eb::BoundedQueue<int> bad(0);
    } catch (const std::invalid_argument &) {
        threw = true;
    }
    CHECK(threw);
}

void test_pop_for_times_out_when_empty() {
    eb::BoundedQueue<int> q(1);
    const auto start = std::chrono::steady_clock::now();
    CHECK(!q.pop_for(std::chrono::milliseconds(20)).has_value());
    CHECK(std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(15));
}

// A producer thread pushes increasing numbers into a small queue while the consumer pops.
// Whatever gets dropped, the consumer must see a strictly increasing sequence, and
// received + dropped must equal sent.
void test_producer_consumer() {
    constexpr std::uint64_t kCount = 200000;
    eb::BoundedQueue<std::uint64_t> q(8);
    std::atomic<bool> done{false};
    std::thread producer([&] {
        for (std::uint64_t i = 1; i <= kCount; ++i) {
            q.push(i);
        }
        done = true;
    });

    std::uint64_t received = 0, last = 0;
    bool increasing = true;
    while (!done || q.size() > 0) {
        if (auto v = q.pop_for(std::chrono::milliseconds(5))) {
            increasing = increasing && *v > last;
            last = *v;
            ++received;
        }
    }
    producer.join();

    CHECK(increasing);
    CHECK(last == kCount); // the newest item is never dropped
    CHECK(received + q.dropped() == kCount);
    std::cout << "  producer/consumer: received " << received << ", dropped " << q.dropped() << '\n';
}

} // namespace

int main() {
    std::cout << "eb_engine " << eb::engine_version() << " (OpenEB " << eb::openeb_version() << ")\n";
    test_fifo_order();
    test_full_queue_drops_oldest();
    test_move_only_items();
    test_clear_and_zero_capacity();
    test_pop_for_times_out_when_empty();
    test_producer_consumer();
    if (g_failures > 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "PASS\n";
    return 0;
}
