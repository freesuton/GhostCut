#pragma once
#include <array>
#include <vector>
#include <algorithm>
#include <cmath>

// Minimize squared distance to a time-smoothed path plus L1 penalties on
// velocity, acceleration and jerk. Iteratively reweighted least squares with
// a banded Cholesky solve costs O(n) per iteration. All times are source PTS.
namespace {
using Band = std::array<double,4>;
struct Difference { Band coefficients; double weight; int index, order; };

void refineAxis(const double *times, const double *raw, double *values, int count,
                double smooth, double budget) {
    if (count < 4 || smooth <= 0) return;
    const double dt = (times[count-1]-times[0]) / (count-1);
    if (!(dt > 0)) return;
    const double rate = std::clamp(1./(30*dt), .5, 3.);
    // DaVinci-aligned L1 sparsity weights: lock stationary tremor and flatten
    // acceleration/jerk into clean piecewise-constant or linear camera moves.
    const double penalties[] = {0, .0045, .045, .12};
    const double strengthScale = smooth * (0.6 + 1.4 * smooth);
    std::vector<double> guide(values, values+count), rhs(count);
    std::vector<Band> matrix(count);
    std::vector<Difference> rows;
    rows.reserve(count*3);
    // Non-uniform divided differences preserve a constant angular or linear
    // pan even when frame intervals vary. Smoothly relax velocity lock during pans.
    for (int i=1; i<count; ++i) {
        for (int k=1; k<=std::min(i,3); ++k) {
            Band c{};
            double fact = k==3 ? 6 : k;
            for (int j=0; j<=k; ++j) {
                c[j]=fact;
                for (int l=0; l<=k; ++l) if (l!=j) {
                    double diff=(times[i-j]-times[i-l])/dt;
                    c[j]/=std::copysign(std::max(.25,std::abs(diff)),diff);
                }
            }
            double w = penalties[k]*strengthScale*std::pow(rate,k);
            if (k==1) {
                double v=std::abs(guide[i]-guide[i-1])*rate;
                double ratio=v/0.004;
                w /= (1.0 + ratio*ratio);
            }
            rows.push_back({c,w,i,k});
        }
    }
    std::vector<double> smoothRaw(count);
    for (int i=0; i<count; ++i) {
        smoothRaw[i] = 0.25 * raw[std::max(0, i-1)] + 0.50 * raw[i] + 0.25 * raw[std::min(count-1, i+1)];
    }
    for (int pass=0; pass<10; ++pass) {
        for (int i=0; i<count; ++i) {
            // Soft crop constraint pulls smoothly toward the clamped trajectory (never raw
            // 1-frame jitter) before the exact four-corner fit limits the final warp.
            double clamped = std::clamp(guide[i], smoothRaw[i] - budget, smoothRaw[i] + budget);
            double extra = std::max(0., std::abs(values[i] - smoothRaw[i]) - budget);
            double pull = std::min(12., extra / (budget + 1e-3) * 4.);
            matrix[i] = {1 + pull, 0, 0, 0};
            rhs[i] = guide[i] + pull * clamped;
        }
        for (auto &row : rows) {
            double d=0;
            for (int j=0; j<=row.order; ++j) d+=row.coefficients[j]*values[row.index-j];
            double w=row.weight/std::hypot(d,.00004);
            for (int j=0; j<=row.order; ++j)
                for (int l=j; l<=row.order; ++l)
                    matrix[row.index-j][l-j]+=w*row.coefficients[j]*row.coefficients[l];
        }
        for (int i=0; i<count; ++i) {
            for (int j=std::max(0,i-3); j<=i; ++j) {
                double v=matrix[i][i-j];
                for (int k=std::max(0,i-3); k<j; ++k) v-=matrix[i][i-k]*matrix[j][j-k];
                matrix[i][i-j]=i==j ? std::sqrt(std::max(v,1e-10)) : v/matrix[j][0];
            }
            for (int j=std::max(0,i-3); j<i; ++j) rhs[i]-=matrix[i][i-j]*rhs[j];
            rhs[i]/=matrix[i][0];
        }
        for (int i=count-1; i>=0; --i) {
            double v=rhs[i];
            for (int j=i+1; j<std::min(i+4,count); ++j) v-=matrix[j][j-i]*values[j];
            values[i]=v/matrix[i][0];
        }
    }
}
}
