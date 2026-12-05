#include "learner.h"

#include "signallab/ml/model.hpp"

#include <QElapsedTimer>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace studio::learner {

using nlohmann::json;

namespace {

// Area under the ROC curve: probability that a random fault frame scores above a random
// normal frame (ties count half).
double rocAuc(const std::vector<double>& normal, const std::vector<double>& fault) {
    if (normal.empty() || fault.empty()) return -1;
    std::vector<std::pair<double, int>> all;
    for (double v : normal) all.push_back({v, 0});
    for (double v : fault) all.push_back({v, 1});
    std::sort(all.begin(), all.end());
    double rankSum = 0;
    for (std::size_t i = 0; i < all.size();) {
        std::size_t j = i;
        while (j < all.size() && all[j].first == all[i].first) ++j;
        const double rank = (static_cast<double>(i) + static_cast<double>(j - 1)) / 2.0 + 1.0;
        for (std::size_t k = i; k < j; ++k) if (all[k].second == 1) rankSum += rank;
        i = j;
    }
    const double nf = static_cast<double>(fault.size()), nn = static_cast<double>(normal.size());
    return (rankSum - nf * (nf + 1) / 2.0) / (nf * nn);
}

double macroF1(const std::vector<std::vector<int>>& c) {
    double sum = 0;
    int n = 0;
    for (std::size_t k = 0; k < c.size(); ++k) {
        double tp = c[k][k], fp = 0, fn = 0;
        for (std::size_t j = 0; j < c.size(); ++j) {
            if (j == k) continue;
            fp += c[j][k];
            fn += c[k][j];
        }
        if (tp + fp + fn == 0) continue;
        sum += 2 * tp / (2 * tp + fp + fn);
        ++n;
    }
    return n ? sum / n : 0;
}

}  // namespace

HealthMetrics healthMetrics(const std::vector<std::vector<double>>& runs) {
    HealthMetrics m;
    std::vector<double> starts, ends;
    int used = 0;
    for (const auto& raw : runs) {
        if (raw.size() < 8) continue;
        // 5-point moving average
        std::vector<double> x(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i) {
            const std::size_t a = i >= 2 ? i - 2 : 0, b = std::min(raw.size() - 1, i + 2);
            double s = 0;
            for (std::size_t k = a; k <= b; ++k) s += raw[k];
            x[i] = s / static_cast<double>(b - a + 1);
        }
        int up = 0, down = 0;
        for (std::size_t i = 1; i < x.size(); ++i) {
            if (x[i] > x[i - 1]) ++up;
            else if (x[i] < x[i - 1]) ++down;
        }
        m.monotonicity += std::fabs(static_cast<double>(up - down)) / static_cast<double>(x.size() - 1);
        // Spearman: correlation of ranks with time (time ranks are 0..n-1)
        std::vector<std::size_t> order(raw.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return raw[a] < raw[b]; });
        std::vector<double> rank(raw.size());
        for (std::size_t i = 0; i < order.size();) {
            std::size_t j = i;
            while (j + 1 < order.size() && raw[order[j + 1]] == raw[order[i]]) ++j;
            for (std::size_t k = i; k <= j; ++k) rank[order[k]] = (static_cast<double>(i) + static_cast<double>(j)) / 2.0;
            i = j + 1;
        }
        const double n = static_cast<double>(raw.size()), mean = (n - 1) / 2;
        double sxy = 0, sxx = 0, syy = 0;
        for (std::size_t i = 0; i < raw.size(); ++i) {
            const double dx = static_cast<double>(i) - mean, dy = rank[i] - mean;
            sxy += dx * dy;
            sxx += dx * dx;
            syy += dy * dy;
        }
        m.trendability += sxx > 0 && syy > 0 ? std::fabs(sxy / std::sqrt(sxx * syy)) : 0.0;
        const std::size_t tenth = std::max<std::size_t>(1, raw.size() / 10);
        double s0 = 0, s1 = 0;
        for (std::size_t i = 0; i < tenth; ++i) {
            s0 += raw[i];
            s1 += raw[raw.size() - 1 - i];
        }
        starts.push_back(s0 / static_cast<double>(tenth));
        ends.push_back(s1 / static_cast<double>(tenth));
        ++used;
    }
    if (used == 0) return m;
    m.monotonicity /= used;
    m.trendability /= used;
    if (used >= 2) {
        double me = 0, md = 0;
        for (std::size_t i = 0; i < ends.size(); ++i) {
            me += ends[i];
            md += std::fabs(ends[i] - starts[i]);
        }
        me /= static_cast<double>(ends.size());
        md /= static_cast<double>(ends.size());
        double v = 0;
        for (double e : ends) v += (e - me) * (e - me);
        const double sd = std::sqrt(v / static_cast<double>(ends.size() - 1));
        m.prognosability = md > 0 ? std::exp(-sd / md) : 0.0;
        m.score = (m.monotonicity + m.trendability + m.prognosability) / 3.0;
    } else {
        m.score = (m.monotonicity + m.trendability) / 2.0;
    }
    return m;
}

Data prepare(const json& pipeline, const std::string& ref, const std::vector<python::Segment>& segments, int framesPerSegment,
             Split split) {
    Data d;
    d.frames = python::collectSegments(pipeline, ref, segments, framesPerSegment, &d.segment);
    if (!d.frames.error.isEmpty()) {
        d.error = d.frames.error;
        return d;
    }
    // Segments per label, in order; the last one of each label is the unseen test segment.
    std::map<std::string, std::vector<int>> segsOfLabel;
    for (std::size_t i = 0; i < d.segment.size(); ++i) {
        auto& v = segsOfLabel[d.frames.y[i]];
        if (std::find(v.begin(), v.end(), d.segment[i]) == v.end()) v.push_back(d.segment[i]);
    }
    bool everyLabelTwice = !segsOfLabel.empty();
    for (const auto& [label, v] : segsOfLabel) everyLabelTwice = everyLabelTwice && v.size() >= 2;
    bool recordings = !segments.empty();
    for (const auto& s : segments) recordings = recordings && s.recording;
    d.unseen = split == Split::UnseenSegments ? everyLabelTwice
               : split == Split::Automatic   ? everyLabelTwice && recordings
                                             : false;
    d.test.assign(d.segment.size(), false);
    if (d.unseen) {
        std::set<int> held;
        for (const auto& [label, v] : segsOfLabel) held.insert(v.back());
        for (std::size_t i = 0; i < d.segment.size(); ++i) d.test[i] = held.count(d.segment[i]) > 0;
        d.splitNote = "Tested on unseen segments: the last segment of each label, not used for training.";
    } else {
        // Last 30 % of every segment tests.
        std::map<int, int> count, seen;
        for (int s : d.segment) ++count[s];
        for (std::size_t i = 0; i < d.segment.size(); ++i) {
            const int s = d.segment[i];
            d.test[i] = seen[s]++ >= static_cast<int>(std::ceil(0.7 * count[s]));
        }
        d.splitNote = split == Split::UnseenSegments
                          ? "Unseen segments need two or more segments per label; tested on the last 30 % of each segment instead."
                          : "Tested on the last 30 % of each segment. For recordings this is optimistic (neighbouring frames "
                            "are similar); add a second segment per label to test on unseen data.";
    }
    // Fisher score per feature: spread of the label means over the spread within the labels.
    const std::size_t nf = d.frames.names.size();
    std::map<std::string, std::vector<std::size_t>> byLabel;
    for (std::size_t i = 0; i < d.frames.y.size(); ++i) byLabel[d.frames.y[i]].push_back(i);
    for (std::size_t f = 0; f < nf; ++f) {
        double mean = 0;
        for (const auto& x : d.frames.X) mean += x[f];
        mean /= static_cast<double>(d.frames.X.size());
        double between = 0, within = 0;
        for (const auto& [label, idx] : byLabel) {
            double m = 0;
            for (std::size_t i : idx) m += d.frames.X[i][f];
            m /= static_cast<double>(idx.size());
            between += static_cast<double>(idx.size()) * (m - mean) * (m - mean);
            for (std::size_t i : idx) within += (d.frames.X[i][f] - m) * (d.frames.X[i][f] - m);
        }
        d.ranking.push_back({d.frames.names[f], within > 0 ? between / within : (between > 0 ? 1e9 : 0)});
    }
    std::sort(d.ranking.begin(), d.ranking.end(), [](const auto& a, const auto& b) { return a.second > b.second; });

    // Prognostic ranking: each segment as one run, in time order
    std::map<int, std::vector<std::size_t>> framesOf;
    for (std::size_t i = 0; i < d.segment.size(); ++i) framesOf[d.segment[i]].push_back(i);
    for (std::size_t f = 0; f < nf; ++f) {
        std::vector<std::vector<double>> runs;
        for (const auto& [seg, idx] : framesOf) {
            std::vector<double> x;
            for (std::size_t i : idx) x.push_back(d.frames.X[i][f]);
            runs.push_back(std::move(x));
        }
        d.rankingPrognostic.push_back({d.frames.names[f], healthMetrics(runs).score});
    }
    std::sort(d.rankingPrognostic.begin(), d.rankingPrognostic.end(), [](const auto& a, const auto& b) { return a.second > b.second; });

    // Unsupervised: Laplacian score (He, Cai, Niyogi 2005) on a 5-nearest-neighbour graph of the
    // standardised frames (at most 1200 frames)
    {
        const std::size_t step = std::max<std::size_t>(1, d.frames.X.size() / 1200);
        std::vector<std::vector<double>> Z;
        for (std::size_t i = 0; i < d.frames.X.size(); i += step) Z.push_back(d.frames.X[i]);
        const std::size_t n = Z.size();
        if (n >= 10 && nf > 0) {
            for (std::size_t f = 0; f < nf; ++f) {
                double mu = 0, sd = 0;
                for (const auto& z : Z) mu += z[f];
                mu /= static_cast<double>(n);
                for (const auto& z : Z) sd += (z[f] - mu) * (z[f] - mu);
                sd = std::sqrt(sd / static_cast<double>(n));
                for (auto& z : Z) z[f] = sd > 0 ? (z[f] - mu) / sd : 0.0;
            }
            const std::size_t k = 5;
            std::vector<std::vector<std::pair<std::size_t, double>>> nb(n);
            double meanD = 0;
            for (std::size_t i = 0; i < n; ++i) {
                std::vector<std::pair<double, std::size_t>> dist;
                for (std::size_t j = 0; j < n; ++j) {
                    if (j == i) continue;
                    double s = 0;
                    for (std::size_t f = 0; f < nf; ++f) s += (Z[i][f] - Z[j][f]) * (Z[i][f] - Z[j][f]);
                    dist.push_back({s, j});
                }
                std::partial_sort(dist.begin(), dist.begin() + static_cast<std::ptrdiff_t>(std::min(k, dist.size())), dist.end());
                for (std::size_t q = 0; q < std::min(k, dist.size()); ++q) {
                    nb[i].push_back({dist[q].second, dist[q].first});
                    meanD += dist[q].first;
                }
            }
            meanD = std::max(1e-12, meanD / static_cast<double>(n * k));
            // symmetric heat-kernel weights
            std::vector<std::map<std::size_t, double>> W(n);
            for (std::size_t i = 0; i < n; ++i) {
                for (const auto& [j, d2] : nb[i]) {
                    const double wgt = std::exp(-d2 / meanD);
                    W[i][j] = std::max(W[i][j], wgt);
                    W[j][i] = std::max(W[j][i], wgt);
                }
            }
            std::vector<double> deg(n, 0.0);
            for (std::size_t i = 0; i < n; ++i) for (const auto& [j, wgt] : W[i]) deg[i] += wgt;
            double dsum = 0;
            for (double v : deg) dsum += v;
            for (std::size_t f = 0; f < nf; ++f) {
                double fd = 0;
                for (std::size_t i = 0; i < n; ++i) fd += Z[i][f] * deg[i];
                const double shift = fd / dsum;
                double num = 0, den = 0;
                for (std::size_t i = 0; i < n; ++i) {
                    const double fi = Z[i][f] - shift;
                    den += fi * fi * deg[i];
                    for (const auto& [j, wgt] : W[i]) {
                        const double fj = Z[j][f] - shift;
                        num += 0.5 * wgt * (fi - fj) * (fi - fj);
                    }
                }
                const double score = den > 0 ? num / den : 1.0;
                d.rankingUnsupervised.push_back({d.frames.names[f], std::max(0.0, 1.0 - score)});
            }
            std::sort(d.rankingUnsupervised.begin(), d.rankingUnsupervised.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        }
    }
    return d;
}

Result evaluate(const Data& data, const python::BlockFile& block, const json& params) {
    Result r;
    r.params = params.is_object() ? params : json::object();
    r.name = block.name;
    r.path = block.path;
    r.title = block.block.is_object() ? QString::fromStdString(block.block.value("title", "")) : block.name;
    r.task = block.block.is_object() ? QString::fromStdString(block.block.value("task", "")) : QString();
    if (r.task.isEmpty()) {
        const python::Result d = python::describe(block.name, block.code);
        if (!d.ok) {
            r.error = d.error;
            return r;
        }
        r.title = QString::fromStdString(d.data.value("title", ""));
        r.task = QString::fromStdString(d.data.value("task", ""));
    }
    if (r.task != "classify" && r.task != "anomaly") {
        r.error = "the Learner compares classifiers and anomaly detectors";
        return r;
    }
    const auto& f = data.frames;
    const std::string normal = f.classes.empty() ? std::string() : f.classes.front();
    std::vector<std::vector<double>> Xtr;
    std::vector<std::string> ytr;
    for (std::size_t i = 0; i < f.X.size(); ++i) {
        if (data.test[i]) continue;
        if (r.task == "anomaly" && f.y[i] != normal) continue;  // detectors learn the normal state only
        Xtr.push_back(f.X[i]);
        ytr.push_back(f.y[i]);
    }
    if (Xtr.size() < 5) {
        r.error = "too few training frames";
        return r;
    }
    json job = {{"name", block.name.toStdString()}, {"code", block.code.toStdString()}, {"params", r.params},
                {"X", Xtr}, {"names", f.names}, {"source", f.source.toStdString()}};
    if (r.task == "classify") {
        job["y"] = ytr;
        job["classes"] = f.classes;
    }
    const python::Result pr = python::run("train", job, 600000);
    if (!pr.ok) {
        r.error = pr.error;
        return r;
    }
    r.model = pr.data["model"];
    r.bytes = static_cast<int>(r.model.dump().size());
    r.trainFrames = static_cast<int>(Xtr.size());
    try {
        signallab::ml::Model m = signallab::ml::Model::from_json(r.model);
        std::vector<std::size_t> idx;
        for (const auto& name : m.features()) {
            idx.push_back(static_cast<std::size_t>(std::find(f.names.begin(), f.names.end(), name) - f.names.begin()));
        }
        std::vector<double> x(idx.size()), y(m.output_size());
        auto run = [&](const std::vector<double>& row) {
            for (std::size_t j = 0; j < idx.size(); ++j) x[j] = row[idx[j]];
            m.evaluate(x.data(), y.data());
        };
        // Python = C++ on the training frames
        const auto pyOut = pr.data["python_out"].get<std::vector<std::vector<double>>>();
        for (std::size_t i = 0; i < Xtr.size() && i < pyOut.size(); ++i) {
            run(Xtr[i]);
            for (std::size_t j = 0; j < y.size() && j < pyOut[i].size(); ++j) {
                r.maxDiff = std::max(r.maxDiff, std::fabs(y[j] - pyOut[i][j]) / std::max(1.0, std::fabs(pyOut[i][j])));
            }
        }
        r.model["trained"]["check"] = {{"max_rel_diff", r.maxDiff}, {"ok", r.maxDiff <= 1e-9}, {"frames", r.trainFrames}};

        QElapsedTimer timer;
        timer.start();
        int evaluated = 0;
        if (r.task == "classify") {
            r.labels = f.classes;
            const std::size_t k = r.labels.size();
            r.confusion.assign(k, std::vector<int>(k, 0));
            for (std::size_t i = 0; i < f.X.size(); ++i) {
                if (!data.test[i]) continue;
                run(f.X[i]);
                ++evaluated;
                const auto pred = static_cast<std::size_t>(std::max_element(y.begin(), y.end()) - y.begin());
                const auto actual = static_cast<std::size_t>(std::find(r.labels.begin(), r.labels.end(), f.y[i]) - r.labels.begin());
                if (actual < k && pred < k) ++r.confusion[actual][pred];
            }
        } else {
            // Threshold: the largest normal training score plus half its distance from the median.
            // Unlike a multiple of the largest score this also suits bounded scores (an isolation
            // forest scores about 0.45 when healthy, never above 1).
            std::vector<double> sc;
            for (const auto& row : Xtr) {
                run(row);
                sc.push_back(y[0]);
            }
            std::sort(sc.begin(), sc.end());
            const double top = sc.back(), median = sc[sc.size() / 2];
            r.threshold = top + 0.5 * (top - median);
            // A model that brings its own decision threshold (e.g. scikit-learn's for an isolation forest) uses it.
            if (r.model.contains("threshold") && r.model["threshold"].is_number()) r.threshold = r.model["threshold"].get<double>();
            r.labels = {normal, "fault"};
            r.confusion.assign(2, std::vector<int>(2, 0));
            std::vector<double> sn, sf;
            for (std::size_t i = 0; i < f.X.size(); ++i) {
                if (!data.test[i]) continue;
                run(f.X[i]);
                ++evaluated;
                const bool fault = f.y[i] != normal;
                (fault ? sf : sn).push_back(y[0]);
                ++r.confusion[fault ? 1 : 0][y[0] > r.threshold ? 1 : 0];
            }
            r.auc = rocAuc(sn, sf);
        }
        r.usPerFrame = evaluated ? static_cast<double>(timer.nsecsElapsed()) / 1000.0 / evaluated : 0;
        r.testFrames = evaluated;
        int correct = 0, total = 0;
        for (std::size_t a = 0; a < r.confusion.size(); ++a) {
            for (std::size_t p = 0; p < r.confusion.size(); ++p) {
                total += r.confusion[a][p];
                if (a == p) correct += r.confusion[a][p];
            }
        }
        r.accuracy = total ? static_cast<double>(correct) / total : 0;
        r.f1 = macroF1(r.confusion);
    } catch (const std::exception& ex) {
        r.error = QString("the model does not run in the C++ engine: %1").arg(ex.what());
        return r;
    }
    r.ok = true;
    return r;
}

std::vector<json> variants(const json& specs, int perBlock) {
    std::vector<json> out = {json::object()};  // the defaults
    if (!specs.is_array()) return out;
    for (const auto& p : specs) {
        if (static_cast<int>(out.size()) >= perBlock) break;
        const std::string type = p.value("type", "");
        if (type != "integer" && type != "number") continue;
        const double def = p.value("default", 0.0);
        const double lo = p.contains("min") ? p["min"].get<double>() : -1e300;
        const double hi = p.contains("max") ? p["max"].get<double>() : 1e300;
        for (double f : {0.5, 2.0}) {
            if (static_cast<int>(out.size()) >= perBlock) break;
            double v = std::clamp(def * f, lo, hi);
            if (type == "integer") v = std::round(v);
            if (v == def || !(def != 0)) continue;
            json j = json::object();
            if (type == "integer") j[p.value("key", "")] = static_cast<long long>(v);
            else j[p.value("key", "")] = v;
            out.push_back(j);
        }
    }
    return out;
}

bool fits(const Result& r, const Limits& l) {
    return r.ok && (l.maxUsPerFrame <= 0 || r.usPerFrame <= l.maxUsPerFrame) && (l.maxKB <= 0 || r.bytes <= l.maxKB * 1024);
}

int best(const std::vector<Result>& results) {
    int b = -1;
    auto key = [](const Result& r) { return r.task == "anomaly" ? std::max(r.auc, 0.0) * 10 + r.f1 : r.f1; };
    for (int i = 0; i < static_cast<int>(results.size()); ++i) {
        const auto& r = results[static_cast<std::size_t>(i)];
        if (!r.ok || !r.fits) continue;
        if (b < 0) {
            b = i;
            continue;
        }
        const auto& o = results[static_cast<std::size_t>(b)];
        const double kr = key(r), ko = key(o);
        if (kr > ko + 1e-12 || (std::fabs(kr - ko) <= 1e-12 && r.usPerFrame < o.usPerFrame)) b = i;
    }
    return b;
}

QString summary(const Result& r) {
    if (!r.ok) return r.title + ": " + r.error;
    QString s = QString("%1: accuracy %2 %, F1 %3").arg(r.title).arg(100 * r.accuracy, 0, 'f', 1).arg(r.f1, 0, 'f', 3);
    if (r.auc >= 0) s += QString(", AUC %1").arg(r.auc, 0, 'f', 3);
    s += QString(", %1 µs/frame, %2 kB, Python = C++ (max %3)").arg(r.usPerFrame, 0, 'f', 1).arg(r.bytes / 1024).arg(r.maxDiff, 0, 'g', 2);
    return s;
}

}  // namespace studio::learner
