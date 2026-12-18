#pragma once

// Lock-free single-producer / single-consumer ring of floats (capture thread
// → writer thread). push is all-or-nothing, so a full ring is a clean
// dropout, never a torn frame.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <vector>

namespace quewi::record {

class SpscRing {
public:
    explicit SpscRing(size_t capacity) : m_buf(capacity ? capacity : 1), m_cap(capacity ? capacity : 1) {}

    size_t capacity() const { return m_cap; }
    size_t available() const { return m_w.load(std::memory_order_acquire) - m_r.load(std::memory_order_acquire); }
    size_t freeSpace() const { return m_cap - available(); }

    bool push(const float *src, size_t n) { return write(src, n); }
    bool pushZeros(size_t n) { return write(nullptr, n); }

    size_t pop(float *dst, size_t max)
    {
        const size_t r = m_r.load(std::memory_order_relaxed);
        const size_t w = m_w.load(std::memory_order_acquire);
        const size_t n = std::min(max, w - r);
        const size_t at = r % m_cap;
        const size_t first = std::min(n, m_cap - at);
        std::memcpy(dst, m_buf.data() + at, first * sizeof(float));
        if (n > first) std::memcpy(dst + first, m_buf.data(), (n - first) * sizeof(float));
        m_r.store(r + n, std::memory_order_release);
        return n;
    }

private:
    bool write(const float *src, size_t n)
    {
        const size_t w = m_w.load(std::memory_order_relaxed);
        const size_t r = m_r.load(std::memory_order_acquire);
        if (m_cap - (w - r) < n) return false;
        const size_t at = w % m_cap;
        const size_t first = std::min(n, m_cap - at);
        if (src) {
            std::memcpy(m_buf.data() + at, src, first * sizeof(float));
            if (n > first) std::memcpy(m_buf.data(), src + first, (n - first) * sizeof(float));
        } else {
            std::fill_n(m_buf.data() + at, first, 0.f);
            if (n > first) std::fill_n(m_buf.data(), n - first, 0.f);
        }
        m_w.store(w + n, std::memory_order_release);
        return true;
    }

    std::vector<float> m_buf;
    size_t m_cap;
    std::atomic<size_t> m_w{ 0 };
    std::atomic<size_t> m_r{ 0 };
};

} // namespace quewi::record
