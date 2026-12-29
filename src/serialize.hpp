// Little-endian binary encoding with bounds-checked reads.
#pragma once
#include <cstring>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

#include "platform.hpp"

namespace vs {

class ByteWriter {
public:
    void reserve(size_t bytes) { out_.reserve(bytes); }
    template <class T>
        requires std::is_arithmetic_v<T>
    void put(T v) {
        const auto* p = reinterpret_cast<const uint8_t*>(&v);
        out_.insert(out_.end(), p, p + sizeof v);
    }
    void str(const std::string& s) {
        put(static_cast<uint32_t>(s.size()));
        out_.insert(out_.end(), s.begin(), s.end());
    }
    template <class T>
        requires std::is_trivially_copyable_v<T>
    void array(std::span<const T> v) {
        put(static_cast<uint64_t>(v.size()));
        const auto* p = reinterpret_cast<const uint8_t*>(v.data());
        out_.insert(out_.end(), p, p + v.size() * sizeof(T));
    }
    template <class T>
    void array(const std::vector<T>& v) {
        array(std::span<const T>(v));
    }
    Bytes take() { return std::move(out_); }

private:
    Bytes out_;
};

class ByteReader {
public:
    explicit ByteReader(std::span<const uint8_t> in) : in_(in) {}

    template <class T>
        requires std::is_arithmetic_v<T>
    T get() {
        T v;
        std::memcpy(&v, need(sizeof v), sizeof v);
        return v;
    }
    std::string str() {
        uint32_t n = get<uint32_t>();
        const uint8_t* p = need(n);
        return std::string(p, p + n);
    }
    template <class T>
        requires std::is_trivially_copyable_v<T>
    std::vector<T> array() {
        uint64_t n = get<uint64_t>();
        if (n > remaining() / sizeof(T)) throw Error("truncated data");
        std::vector<T> v(static_cast<size_t>(n));
        const uint8_t* p = need(v.size() * sizeof(T));
        if (!v.empty()) std::memcpy(v.data(), p, v.size() * sizeof(T));
        return v;
    }
    // For counts of variable-size items: every item takes at least one byte.
    uint32_t count() {
        uint32_t n = get<uint32_t>();
        if (n > remaining()) throw Error("truncated data");
        return n;
    }
    const uint8_t* need(size_t n) {
        if (n > remaining()) throw Error("truncated data");
        const uint8_t* p = in_.data() + pos_;
        pos_ += n;
        return p;
    }
    size_t remaining() const { return in_.size() - pos_; }

private:
    std::span<const uint8_t> in_;
    size_t pos_ = 0;
};

}  // namespace vs
