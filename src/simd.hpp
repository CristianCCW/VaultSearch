// Dense linear algebra used by the embedding model and vector search.
// AVX2+FMA is chosen at run time when the CPU has it; otherwise portable code runs.
#pragma once
#include <cstddef>
#include <vector>

namespace vs::simd {

bool hasAvx2();
const char* backend();
void forceScalar(bool on);  // for tests that compare both paths

float dot(const float* a, const float* b, size_t n);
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

}  // namespace vs::simd
