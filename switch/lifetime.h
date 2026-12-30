#pragma once
#include <atomic>
struct GuestStop {};
inline std::atomic<bool> nx_stopping{false};
