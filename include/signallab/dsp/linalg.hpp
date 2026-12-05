#pragma once

// Small dense linear algebra for detectors. Feature vectors are short (a few to a few dozen
// values), so plain row-major vectors and O(n^3) factorisations are enough. Nothing here
// allocates after the caller has sized its buffers, so the solve is real-time safe.

#include <cstddef>
#include <vector>

namespace signallab {
namespace dsp {

// In-place Cholesky factorisation of a symmetric positive definite n x n matrix (row-major):
// on return the lower triangle holds L with A = L L^T and the strict upper triangle is zero.
// Returns false (leaving `a` unspecified) if the matrix is not positive definite.
bool cholesky(std::vector<double>& a, std::size_t n);

// Solves L x = b for lower-triangular L (forward substitution). x may alias b.
void solve_lower(const std::vector<double>& l, std::size_t n, const double* b, double* x);

// Mahalanobis distance sqrt(d^T A^-1 d) given the Cholesky factor L of A.
// `work` must hold n values.
double mahalanobis_distance(const std::vector<double>& l, std::size_t n, const double* d, double* work);

// Two-sided standard normal quantile: z such that P(|Z| <= z) = confidence (0 < c < 1).
double normal_two_sided_z(double confidence);

// Chi-square distribution with k degrees of freedom: P(X <= x), and its p-quantile.
double chi2_cdf(double x, double k);
double chi2_quantile(double p, double k);

// Robust location and scatter: the Minimum Covariance Determinant (Rousseeuw and Van
// Driessen's FastMCD with deterministic starts). Finds the h = support_fraction x N rows of
// X (row-major, N x n) whose covariance has the smallest determinant, scales it to be
// consistent at the normal distribution, then reweights once: the classical estimate of the
// rows within the 97.5 % chi-square quantile. A minority of faulty or transient frames in a
// "healthy" baseline then neither moves the mean nor inflates the covariance. Allocates;
// for fitting, not for process(). Throws std::invalid_argument when N <= n.
struct RobustCovariance {
    std::vector<double> mean, cov;
    std::size_t support = 0;   // h, the rows of the raw MCD
    std::size_t outliers = 0;  // rows the reweighted estimate left out
};
RobustCovariance min_cov_det(const std::vector<double>& x, std::size_t rows, std::size_t n, double support_fraction = 0.75);

}  // namespace dsp
}  // namespace signallab
