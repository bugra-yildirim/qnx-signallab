#include "signallab/dsp/linalg.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace signallab {
namespace dsp {

bool cholesky(std::vector<double>& a, std::size_t n) {
    if (a.size() != n * n) throw std::invalid_argument("cholesky: matrix size does not match n");
    for (std::size_t j = 0; j < n; ++j) {
        double d = a[j * n + j];
        for (std::size_t k = 0; k < j; ++k) d -= a[j * n + k] * a[j * n + k];
        if (!(d > 0.0) || !std::isfinite(d)) return false;
        const double ljj = std::sqrt(d);
        a[j * n + j] = ljj;
        for (std::size_t i = j + 1; i < n; ++i) {
            double s = a[i * n + j];
            for (std::size_t k = 0; k < j; ++k) s -= a[i * n + k] * a[j * n + k];
            a[i * n + j] = s / ljj;
        }
        for (std::size_t i = 0; i < j; ++i) a[i * n + j] = 0.0;  // clear the upper triangle
    }
    return true;
}

void solve_lower(const std::vector<double>& l, std::size_t n, const double* b, double* x) {
    for (std::size_t i = 0; i < n; ++i) {
        double s = b[i];
        for (std::size_t k = 0; k < i; ++k) s -= l[i * n + k] * x[k];
        x[i] = s / l[i * n + i];
    }
}

double mahalanobis_distance(const std::vector<double>& l, std::size_t n, const double* d, double* work) {
    solve_lower(l, n, d, work);
    double s = 0.0;
    for (std::size_t i = 0; i < n; ++i) s += work[i] * work[i];
    return std::sqrt(s);
}

double normal_two_sided_z(double confidence) {
    if (!(confidence > 0.0 && confidence < 1.0)) throw std::invalid_argument("confidence must be in (0, 1)");
    // Quantile of the standard normal at p = (1 + c) / 2 by bisection on erf: plenty fast
    // for a value computed once at configuration time, and accurate to ~1e-12.
    const double p = 0.5 * (1.0 + confidence);
    double lo = 0.0, hi = 40.0;
    for (int it = 0; it < 200; ++it) {
        const double mid = 0.5 * (lo + hi);
        const double cdf = 0.5 * (1.0 + std::erf(mid / std::sqrt(2.0)));
        (cdf < p ? lo : hi) = mid;
    }
    return 0.5 * (lo + hi);
}

double chi2_cdf(double x, double k) {
    if (!(k > 0)) throw std::invalid_argument("chi2_cdf: k must be > 0");
    if (!(x > 0)) return 0.0;
    // Regularised lower incomplete gamma P(a, z), a = k/2, z = x/2: series below a + 1,
    // continued fraction (modified Lentz) above.
    const double a = 0.5 * k, z = 0.5 * x;
    const double lg = std::lgamma(a);
    if (z < a + 1.0) {
        double ap = a, sum = 1.0 / a, del = sum;
        for (int i = 0; i < 1000; ++i) {
            ap += 1.0;
            del *= z / ap;
            sum += del;
            if (std::fabs(del) < std::fabs(sum) * 1e-15) break;
        }
        return std::min(1.0, sum * std::exp(-z + a * std::log(z) - lg));
    }
    double b = z + 1.0 - a, c = 1.0 / 1e-300, d = 1.0 / b, h = d;
    for (int i = 1; i < 1000; ++i) {
        const double an = -i * (i - a);
        b += 2.0;
        d = an * d + b;
        if (std::fabs(d) < 1e-300) d = 1e-300;
        c = b + an / c;
        if (std::fabs(c) < 1e-300) c = 1e-300;
        d = 1.0 / d;
        const double del = d * c;
        h *= del;
        if (std::fabs(del - 1.0) < 1e-15) break;
    }
    return std::max(0.0, 1.0 - std::exp(-z + a * std::log(z) - lg) * h);
}

double chi2_quantile(double p, double k) {
    if (!(p > 0.0 && p < 1.0)) throw std::invalid_argument("chi2_quantile: p must be in (0, 1)");
    double lo = 0.0, hi = std::max(1.0, k);
    while (chi2_cdf(hi, k) < p) hi *= 2.0;
    for (int it = 0; it < 200 && hi - lo > 1e-13 * hi; ++it) {
        const double mid = 0.5 * (lo + hi);
        (chi2_cdf(mid, k) < p ? lo : hi) = mid;
    }
    return 0.5 * (lo + hi);
}

namespace {

// Mean and covariance (divided by m - 1) of the selected rows.
void mean_cov(const std::vector<double>& x, std::size_t n, const std::size_t* sel, std::size_t m,
              std::vector<double>& mean, std::vector<double>& cov) {
    mean.assign(n, 0.0);
    cov.assign(n * n, 0.0);
    for (std::size_t r = 0; r < m; ++r) {
        const double* row = &x[sel[r] * n];
        for (std::size_t i = 0; i < n; ++i) mean[i] += row[i];
    }
    for (std::size_t i = 0; i < n; ++i) mean[i] /= static_cast<double>(m);
    std::vector<double> d(n);
    for (std::size_t r = 0; r < m; ++r) {
        const double* row = &x[sel[r] * n];
        for (std::size_t i = 0; i < n; ++i) d[i] = row[i] - mean[i];
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = 0; j <= i; ++j) cov[i * n + j] += d[i] * d[j];
        }
    }
    const double div = m > 1 ? static_cast<double>(m - 1) : 1.0;
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j <= i; ++j) cov[j * n + i] = cov[i * n + j] /= div;
    }
}

// Squared distances of every row from (mean, cov) and log det(cov). A singular cov gets a
// tiny ridge (an exact fit of a subset). Returns false only if that does not help.
bool distances(const std::vector<double>& x, std::size_t rows, std::size_t n, const std::vector<double>& mean,
               const std::vector<double>& cov, std::vector<double>& d2, double& logdet) {
    std::vector<double> l = cov;
    if (!cholesky(l, n)) {
        double tr = 0;
        for (std::size_t i = 0; i < n; ++i) tr += cov[i * n + i];
        l = cov;
        for (std::size_t i = 0; i < n; ++i) l[i * n + i] += 1e-10 * std::max(tr / static_cast<double>(n), 1e-300);
        if (!cholesky(l, n)) return false;
    }
    logdet = 0;
    for (std::size_t i = 0; i < n; ++i) logdet += 2.0 * std::log(l[i * n + i]);
    d2.resize(rows);
    std::vector<double> d(n), w(n);
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t i = 0; i < n; ++i) d[i] = x[r * n + i] - mean[i];
        const double md = mahalanobis_distance(l, n, d.data(), w.data());
        d2[r] = md * md;
    }
    return true;
}

// C-steps: the h rows closest to the current estimate give the next one; the determinant
// never increases. Returns log det of the final estimate.
double c_steps(const std::vector<double>& x, std::size_t rows, std::size_t n, std::size_t h, int max_steps,
               std::vector<double>& mean, std::vector<double>& cov) {
    std::vector<double> d2;
    std::vector<std::size_t> order(rows);
    double best = std::numeric_limits<double>::infinity();
    for (int s = 0; s < max_steps; ++s) {
        double logdet;
        if (!distances(x, rows, n, mean, cov, d2, logdet)) return -std::numeric_limits<double>::infinity();  // exact fit
        if (logdet >= best - 1e-12 * std::fabs(best)) return logdet;  // converged
        best = logdet;
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::nth_element(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(h), order.end(),
                         [&](std::size_t a, std::size_t b) { return d2[a] < d2[b]; });
        mean_cov(x, n, order.data(), h, mean, cov);
    }
    double logdet;
    if (!distances(x, rows, n, mean, cov, d2, logdet)) return -std::numeric_limits<double>::infinity();
    return logdet;
}

double median_of(std::vector<double> v) {
    const std::size_t k = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

}  // namespace

RobustCovariance min_cov_det(const std::vector<double>& x, std::size_t rows, std::size_t n, double support_fraction) {
    if (n == 0 || x.size() != rows * n) throw std::invalid_argument("min_cov_det: data size does not match rows x n");
    if (rows <= n) throw std::invalid_argument("min_cov_det needs more rows than features");
    const std::size_t h_min = (rows + n + 1) / 2;
    std::size_t h = static_cast<std::size_t>(std::ceil(std::min(std::max(support_fraction, 0.5), 1.0) * static_cast<double>(rows)));
    h = std::min(rows, std::max(h, h_min));

    // Starts: the classical estimate, and 30 random (n + 1)-subsets from a fixed seed, so the
    // same data always give the same result (Windows = QNX).
    struct Candidate {
        std::vector<double> mean, cov;
        double logdet;
    };
    std::vector<Candidate> cands;
    std::vector<std::size_t> all(rows);
    std::iota(all.begin(), all.end(), std::size_t{0});
    {
        Candidate c;
        mean_cov(x, n, all.data(), rows, c.mean, c.cov);
        c.logdet = c_steps(x, rows, n, h, 2, c.mean, c.cov);
        cands.push_back(std::move(c));
    }
    std::uint64_t state = 0x9E3779B97F4A7C15ull;
    const auto next = [&state](std::size_t bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<std::size_t>(state % bound);
    };
    std::vector<std::size_t> pick(rows);
    for (int s = 0; s < 30; ++s) {
        std::iota(pick.begin(), pick.end(), std::size_t{0});
        const std::size_t m = std::min(rows, n + 1);
        for (std::size_t i = 0; i < m; ++i) std::swap(pick[i], pick[i + next(rows - i)]);
        Candidate c;
        mean_cov(x, n, pick.data(), m, c.mean, c.cov);
        c.logdet = c_steps(x, rows, n, h, 2, c.mean, c.cov);
        cands.push_back(std::move(c));
    }
    // the 5 best run to convergence
    std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) { return a.logdet < b.logdet; });
    Candidate* best = nullptr;
    for (std::size_t k = 0; k < std::min<std::size_t>(5, cands.size()); ++k) {
        cands[k].logdet = c_steps(x, rows, n, h, 100, cands[k].mean, cands[k].cov);
        if (!best || cands[k].logdet < best->logdet) best = &cands[k];
    }

    RobustCovariance r;
    r.support = h;
    std::vector<double> d2;
    double logdet;
    // consistency at the normal distribution: the median squared distance of all rows
    // should be the chi-square median
    if (!distances(x, rows, n, best->mean, best->cov, d2, logdet)) {
        r.mean = best->mean;  // an exact fit: more than h rows on a hyperplane
        r.cov = best->cov;
        return r;
    }
    const double med_chi2 = chi2_quantile(0.5, static_cast<double>(n));
    const double scale = median_of(d2) / med_chi2;
    std::vector<double> cov = best->cov;
    for (double& v : cov) v *= scale;
    for (double& v : d2) v /= scale;
    // reweighting
    const double cut = chi2_quantile(0.975, static_cast<double>(n));
    std::vector<std::size_t> keep;
    for (std::size_t i = 0; i < rows; ++i) {
        if (d2[i] <= cut) keep.push_back(i);
    }
    if (keep.size() <= n) {
        r.mean = best->mean;
        r.cov = cov;
        return r;
    }
    mean_cov(x, n, keep.data(), keep.size(), r.mean, r.cov);
    r.outliers = rows - keep.size();
    // the same consistency scaling for the reweighted estimate
    if (distances(x, rows, n, r.mean, r.cov, d2, logdet)) {
        const double s2 = median_of(d2) / med_chi2;
        for (double& v : r.cov) v *= s2;
    }
    return r;
}

}  // namespace dsp
}  // namespace signallab
