// Dense linear algebra used by the embedding model and vector search.
// AVX-512 or AVX2+FMA is chosen at run time when the CPU has it; otherwise portable code runs.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace vs::simd {

enum class Level { Scalar, Avx2, Avx512 };
Level level();  // the best this CPU supports, unless limited
const char* backend();
void limitTo(Level most);  // for tests that compare the code paths

float dot(const float* a, const float* b, size_t n);
// Exact integer product of 8-bit and 16-bit vectors. The caller keeps the sum below 2^31.
int32_t dotI8(const int8_t* a, const int16_t* b, size_t n);
void gelu(float* x, size_t n);                      // exact (erf) form
void softmax(float* x, size_t n);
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

// The same layout with 8-bit weights and one scale per column. The arithmetic stays in float;
// weights are widened as they are read, which needs a quarter of the memory and bandwidth.
struct QuantizedMatrix {
    size_t k = 0, n = 0;
    std::vector<int8_t> data;
    std::vector<float> scale;  // rounded up to whole panels
    void pack(const int8_t* src, const float* scales, size_t rows, size_t cols);
};
void matmulColumns(const float* x, size_t xs, size_t m, const QuantizedMatrix& b, float* out, size_t os, size_t begin,
                   size_t end);

}  // namespace vs::simd
