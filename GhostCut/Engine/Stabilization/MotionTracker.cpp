#include "MotionTracker.h"
#include <opencv2/imgproc.hpp>
#include <opencv2/video/tracking.hpp>
#include <random>
#include <complex>
#include <opencv2/calib3d.hpp>
#include <array>

using cv::Point2f;
using std::vector;

struct GCMotionTracker {
    cv::Mat previous;

    static float squared(Point2f p) { return p.dot(p); }

    using Complex = std::complex<double>;

    // Two-point similarity RANSAC, followed by tile-balanced Huber-weighted refit.
    // Inverse tile-density weights ensure a dense cluster of corners on animated
    // captions or a foreground object cannot outvote sparser background cells.
    static bool fit(const vector<Complex> &src, const vector<Complex> &dst,
                    const vector<double> &cellWeights, int height, GCSimilarity &out) {
        std::mt19937 rng(71);
        std::uniform_int_distribution<size_t> pick(0, src.size()-1);
        double bestScore = 0;
        size_t bestCount = 0;
        Complex a, b;
        for (int k = 0; k < 96; ++k) {
            auto i = pick(rng), j = pick(rng);
            if (std::abs(src[i] - src[j]) < height * 0.12) continue;
            auto m = (dst[i] - dst[j]) / (src[i] - src[j]);
            if (std::abs(std::log(m.real()*m.real()+m.imag()*m.imag())) > .24 || std::abs(std::arg(m)) > .18) continue;
            auto d = dst[i] - m * src[i];
            double score = 0;
            size_t n = 0;
            for (size_t l = 0; l < src.size(); ++l) {
                if (std::norm(m * src[l] + d - dst[l]) <= 6.25) {
                    score += cellWeights[l];
                    ++n;
                }
            }
            if (score > bestScore) { bestScore = score; bestCount = n; a = m; b = d; }
        }
        if (bestCount < 8 || bestCount < src.size() * 0.30) return false;
        for (int iter = 0; iter < 3; ++iter) {
            Complex x{}, y{}, product{};
            double energy = 0, wsum = 0;
            for (size_t i = 0; i < src.size(); ++i) {
                double err2 = std::norm(a * src[i] + b - dst[i]);
                if (err2 > 6.25) continue;
                double w = cellWeights[i] / std::max(1.0, std::sqrt(err2) / 0.85);
                x += w * src[i]; y += w * dst[i];
                product += w * std::conj(src[i]) * dst[i];
                energy += w * std::norm(src[i]);
                wsum += w;
            }
            if (wsum <= 1e-6) return false;
            energy -= std::norm(x) / wsum;
            if (energy < wsum * height * height * 0.0064) return false;
            a = (product - std::conj(x) * y / wsum) / energy;
            b = (y - a * x) / wsum;
        }
        if (std::abs(a) < .88 || std::abs(a) > 1.13 || std::abs(std::arg(a)) > .18) return false;
        out = { b.real()/height, b.imag()/height, std::arg(a), std::log(std::abs(a)) };
        return true;
    }

    // Accept a projective step only when the inliers span the image. A group
    // of points on a moving object cannot constrain the far corners reliably.
    static void homography(const vector<Complex>& src, const vector<Complex>& dst,
                           int width, int height, GCSimilarity &out) {
        if (src.size() < 24) return;
        vector<Point2f> p, q;
        for (size_t i=0; i<src.size(); ++i) {
            p.emplace_back(src[i].real(),src[i].imag());
            q.emplace_back(dst[i].real(),dst[i].imag());
        }
        cv::Mat mask;
        cv::Mat h = cv::findHomography(p, q, cv::RANSAC, 2.0, mask, 350, .995);
        if (h.empty() || cv::countNonZero(mask) < std::max(18., .55 * p.size())) return;
        int quadrants[4] = {};
        for (size_t i=0; i<p.size(); ++i) {
            if (mask.at<uchar>(int(i))) ++quadrants[(p[i].x>0) + 2*(p[i].y>0)];
        }
        if (*std::min_element(quadrants,quadrants+4) < 2) return;
        cv::Matx33d d(width,0,0, 0,height,0, 0,0,1);
        cv::Matx33d m = d.inv() * cv::Matx33d(h) * d;
        if (!cv::checkRange(m) || std::abs(m(2,2)) < 1e-8) return;
        m *= 1./m(2,2);
        double det = cv::determinant(m);
        if (det < .78 || det > 1.28 || std::abs(m(2,0))+std::abs(m(2,1)) > .15) return;
        for (double x : {-.5,.5}) for (double y : {-.5,.5}) {
            auto v = m * cv::Vec3d(x,y,1);
            if (std::hypot(v[0]/v[2]-x,v[1]/v[2]-y) > .17) return;
        }
        out.h00=m(0,0); out.h01=m(0,1); out.h02=m(0,2);
        out.h10=m(1,0); out.h11=m(1,1); out.h12=m(1,2);
        out.h20=m(2,0); out.h21=m(2,1); out.projective=1;
    }

    // Translation RANSAC: one correspondence determines a candidate. Refine
    // the best consensus with all its inliers, rejecting ambiguous frames.
    static bool estimate(const cv::Mat &a, const cv::Mat &b, Point2f &delta, GCSimilarity &similarity) {
        vector<Complex> src, dst;
        vector<Point2f> points, next, back, shifts;
        vector<int> pointCells, validCells;
        // Bound each tile's vote, reducing the leverage of animated captions or textured foregrounds.
        const int cols = 6, rows = 4;
        for (int y = 0; y < rows; y++) {
            for (int x = 0; x < cols; x++) {
                cv::Rect cell(x*a.cols/cols, y*a.rows/rows, a.cols/cols, a.rows/rows);
                vector<Point2f> local;
                cv::goodFeaturesToTrack(a(cell), local, 24, 0.015, 8);
                for (auto p : local) {
                    points.push_back(p + Point2f(cell.x, cell.y));
                    pointCells.push_back(y * cols + x);
                }
            }
        }
        if (points.size() < 8) return false;
        vector<uchar> ok, reverseOK;
        vector<float> err, reverseErr;
        cv::calcOpticalFlowPyrLK(a, b, points, next, ok, err);
        cv::calcOpticalFlowPyrLK(b, a, next, back, reverseOK, reverseErr);
        std::array<int, cols * rows> cellCounts{};
        for (size_t i = 0; i < points.size(); ++i) {
            if (ok[i] && reverseOK[i] && err[i] < 24 &&
                squared(points[i] - back[i]) < 1.5f) {
                shifts.push_back(next[i] - points[i]);
                src.emplace_back(points[i].x - a.cols*.5, points[i].y - a.rows*.5);
                dst.emplace_back(next[i].x - b.cols*.5, next[i].y - b.rows*.5);
                validCells.push_back(pointCells[i]);
                ++cellCounts[pointCells[i]];
            }
        }
        if (shifts.size() < 8 || shifts.size()*5 < points.size()) return false;
        // Detect and strip static digital overlays (burned-in captions, watermarks, HUDs):
        // when at least 4 scene tiles are clearly moving (>0.60 px), corners pinned at ~0 px
        // belong to a 2D overlay rather than the physical camera and must not vote in RANSAC.
        std::array<vector<float>, cols * rows> cellMags;
        for (size_t i = 0; i < shifts.size(); ++i) {
            cellMags[validCells[i]].push_back(std::sqrt(squared(shifts[i])));
        }
        int movingTiles = 0;
        for (int c = 0; c < cols * rows; ++c) {
            auto &m = cellMags[c];
            if (m.size() < 2) continue;
            std::nth_element(m.begin(), m.begin() + m.size()/2, m.end());
            if (m[m.size()/2] > 0.60f) ++movingTiles;
        }
        if (movingTiles >= 4) {
            vector<Complex> fSrc, fDst;
            vector<Point2f> fShifts;
            vector<int> fCells;
            std::array<int, cols * rows> fCounts{};
            for (size_t i = 0; i < shifts.size(); ++i) {
                if (squared(shifts[i]) < 0.09f) continue; // < 0.30 px dead-static overlay corner
                fShifts.push_back(shifts[i]);
                fSrc.push_back(src[i]);
                fDst.push_back(dst[i]);
                fCells.push_back(validCells[i]);
                ++fCounts[validCells[i]];
            }
            if (fShifts.size() >= 8) {
                shifts.swap(fShifts);
                src.swap(fSrc);
                dst.swap(fDst);
                validCells.swap(fCells);
                cellCounts = fCounts;
            }
        }
        vector<double> cellWeights(validCells.size());
        for (size_t i = 0; i < validCells.size(); ++i) {
            cellWeights[i] = 1.0 / std::max(1, cellCounts[validCells[i]]);
        }
        std::mt19937 rng(42);
        std::uniform_int_distribution<size_t> pick(0, shifts.size()-1);
        double bestWeight = 0;
        int best = 0;
        for (int trial = 0; trial < 48; ++trial) {
            auto d = shifts[pick(rng)];
            Point2f sum;
            double wsum = 0;
            int n = 0;
            for (size_t i = 0; i < shifts.size(); ++i) {
                if (squared(shifts[i] - d) <= 6.25f) {
                    float w = float(cellWeights[i]);
                    sum += shifts[i] * w;
                    wsum += w;
                    ++n;
                }
            }
            if (wsum > bestWeight) { bestWeight = wsum; best = n; delta = sum * float(1.0 / wsum); }
        }
        bool translationOK = best >= 8 && best >= 0.35 * shifts.size();
        bool fitted = fit(src, dst, cellWeights, a.rows, similarity);
        homography(src, dst, a.cols, a.rows, similarity);
        if (fitted) {
            if (!translationOK) delta = Point2f(similarity.x * a.rows, similarity.y * a.rows);
            return true;
        }
        if (!translationOK && similarity.projective) {
            delta = Point2f(similarity.h02 * a.cols, similarity.h12 * a.rows);
            translationOK = true;
        }
        similarity.x = double(delta.x)/a.rows;
        similarity.y = double(delta.y)/a.rows;
        return translationOK;
    }
};

GCMotionTracker *GCTrackerCreate() {
    try { return new GCMotionTracker; } catch (...) { return nullptr; }
}
void GCTrackerDestroy(GCMotionTracker *tracker) { delete tracker; }

int GCTrack(GCMotionTracker *tracker, const uint8_t *data, int width, int height,
            int stride, double *dx, double *dy, GCSimilarity *similarity) {
    try {
        if (!tracker || !data || width < 32 || height < 32 || stride < width) return -1;
        cv::Mat source(height, width, CV_8UC1, const_cast<uint8_t *>(data), stride), frame;
        double scale = std::min(1., 960. / std::max(width, height));
        cv::resize(source, frame, cv::Size(), scale, scale, cv::INTER_AREA);
        // Gentle local contrast enhancement only for dark footage, with a
        // noise floor so flat black frames do not acquire false features.
        cv::Scalar mean, deviation;
        cv::meanStdDev(frame, mean, deviation);
        if (mean[0] < 72 && deviation[0] > 4) {
            cv::Mat enhanced;
            cv::createCLAHE(1.6, cv::Size(8,6))->apply(frame, enhanced);
            cv::addWeighted(frame, .5, enhanced, .5, 0, frame);
        }
        *similarity = {};
        Point2f motion;
        bool valid = tracker->previous.size() == frame.size() &&
                     tracker->estimate(tracker->previous, frame, motion, *similarity);
        tracker->previous = frame;
        if (!valid) return 0;
        *dx = motion.x / frame.cols;
        *dy = motion.y / frame.rows;
        return 1;
    } catch (...) { return -1; } // No C++ exceptions across the Swift boundary.
}

#include "OptimalPath.hpp"
int GCRefineAxis(const double *times, const double *raw, double *values, int count, double smooth, double budget) {
    try {
        refineAxis(times, raw, values, count, smooth, budget);
        return 1;
    } catch (...) { return 0; }
}
