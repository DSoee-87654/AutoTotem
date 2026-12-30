#pragma once
#include <chrono>
#include <cstdint>

namespace livereroll {
[[nodiscard]] inline std::int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
} // namespace livereroll
