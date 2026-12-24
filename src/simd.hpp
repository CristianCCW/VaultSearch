// Dense linear algebra used by the embedding model and vector search.
// The best of AVX-512 VNNI, AVX2 VNNI and AVX2+FMA that the CPU has is chosen at run time;
// otherwise portable code runs.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace vs::simd {

enum class Level { Scalar, Avx2, AvxVnni, Avx512 };
Level level();  // the best this CPU supports, unless limited
const char* backend();
void limitTo(Level most);  // for tests that compare the code paths

float dot(const float* a, const float* b, size_t n);
// Exact integer product of 8-bit and 16-bit vectors. The caller keeps the sum below 2^31.
int32_t dotI8(const int8_t* a, const int16_t* b, size_t n);
void gelu(float* x, size_t n);                      // exact (erf) form
void softmax(float* x, size_t n);
// Shifts and scales x to mean 0 and variance 1, then applies the learned scale and shift.
void layerNorm(float* x, const float* scale, const float* shift, size_t n);
void addInPlace(float* y, const float* x, size_t n);

// A k x n matrix repacked into column panels for fast multiplication on the right.
struct PackedMatrix {
    size_t k = 0, n = 0;
    std::vector<float> data;
    void pack(const float* src, size_t rows, size_t cols, size_t stride);  // reuses storage
};

// out (m x B.n, row stride `os`) = X (m x B.k, row stride `xs`) * B
void matmul(const float* x, size_t xs, size_t m, const PackedMatrix& b, float* out, size_t os);

// The same product restricted to columns [begin, end), for splitting work between threads.
// `begin` must be a multiple of kPanel.
inline constexpr size_t kPanel = 16;
void matmulColumns(const float* x, size_t xs, size_t m, const PackedMatrix& b, float* out, size_t os, size_t begin,
                   size_t end);

// A k x n matrix of 8-bit weights with one scale per column, in panels of 16 columns. Four
// rows are interleaved, because the CPU's dot-product instructions add up four products.
struct QuantizedMatrix {
    size_t k = 0, n = 0;
    std::vector<int8_t> data;
    std::vector<float> scale;    // rounded up to whole panels
    std::vector<int32_t> total;  // column sums, to correct for the zero point of the other factor
    void pack(const int8_t* src, const float* scales, size_t rows, size_t cols);
};

// Rows rounded to 7 bits: value = scale * (code - zero), chosen per row from its own range.
struct QuantizedRows {
    size_t rows = 0, k = 0, stride = 0;
    std::vector<uint8_t> codes;
    std::vector<float> scale;
    std::vector<int32_t> zero;
    void assign(const float* x, size_t count, size_t width);  // reuses storage
};

// out (x.rows x b.n, row stride `os`) = X * B + bias, for columns [begin, end). The products
// are whole numbers, so every CPU path gives the same result to the last bit.
void matmulColumns(const QuantizedRows& x, const QuantizedMatrix& b, const float* bias, float* out, size_t os,
                   size_t begin, size_t end);

}  // namespace vs::simd
