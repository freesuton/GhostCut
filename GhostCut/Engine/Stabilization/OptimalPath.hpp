#pragma once
#include <array>
#include <vector>
#include <algorithm>
#include <cmath>

// Minimize L1 penalties on camera velocity, acceleration and jerk subject to the
// exact crop-corridor box constraint |p_i - raw_i| <= budget (Grundmann et al.,
// CVPR 2011). Solved in O(n) per pass via ADMM + IRLS banded Cholesky so tight
// Zoom tiers (108% / 116% / 128%) extract maximum smoothness inside the corridor
// without getting pinned to noisy corridor walls or leaking jitter via attenuation.
namespace {
using Band = std::array<double,4>;
struct Difference { Band coefficients; double weight; int index, order; };

void refineAxis(const double *times, const double *raw, double *values, int count,
                double smooth, double budget) {
    if (count < 4 || smooth <= 0) return;
    const double dt = (times[count-1]-times[0]) / (count-1);
    if (!(dt > 0)) return;
    const double rate = std::clamp(1./(30*dt), .5, 3.);
    const bool constrained = budget < 1e5;

    // L1 sparsity weights on 1st (tripod hold), 2nd (constant pan), and 3rd (constant accel) derivatives.
    // Scale quadratically with smooth so low Smooth removes high-frequency jitter gently while
    // moderate/high Smooth engages the full ADMM L1 tunnel optimum inside the crop budget.
    const double penalties[] = {0, 0.003, 0.38, 1.15};
    const double strengthScale = smooth * (0.18 + 2.2 * smooth);

    std::vector<double> guide(values, values+count), rhs(count);
    std::vector<Band> matrix(count);
    std::vector<Difference> rows;
    rows.reserve(count*3);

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
                double v=std::abs(raw[i]-raw[i-1])*rate;
                double ratio=v/0.0045;
                w /= (1.0 + ratio*ratio);
            }
            rows.push_back({c,w,i,k});
        }
    }

    // Keep the soft guide anchor inside the corridor and fade its weight at higher Smooth
    // so L1 smoothness dominates inside the box instead of pulling the curve onto bumpy walls.
    const double limit = constrained ? 0.94 * budget : 1e9;
    for (int i=0; i<count; ++i) {
        if (constrained) guide[i] = std::clamp(guide[i], raw[i] - limit, raw[i] + limit);
        values[i] = guide[i];
    }

    if (!constrained) {
        for (int pass=0; pass<10; ++pass) {
            for (int i=0; i<count; ++i) {
                matrix[i] = {1.0, 0, 0, 0};
                rhs[i] = guide[i];
            }
            for (auto &row : rows) {
                double d=0;
                for (int j=0; j<=row.order; ++j) d+=row.coefficients[j]*values[row.index-j];
                double w=row.weight/std::hypot(d,.0001);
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
        return;
    }

    // ADMM with exact box projection |p_i - raw_i| <= limit.
    const double sClamped = std::clamp(smooth, 0.0, 1.0);
    const double eps = 0.015 + 1.6 * std::pow(1.0 - sClamped, 2.6);
    std::vector<double> lam(count, 0.0), z(count, 0.0);
    double rho = 0.5;
    for (int pass=0; pass<22; ++pass) {
        for (int i=0; i<count; ++i) {
            z[i] = std::clamp(values[i] + lam[i] / rho, raw[i] - limit, raw[i] + limit);
            matrix[i] = {eps + rho, 0, 0, 0};
            rhs[i] = eps * guide[i] + rho * z[i] - lam[i];
        }
        for (auto &row : rows) {
            double d=0;
            for (int j=0; j<=row.order; ++j) d+=row.coefficients[j]*values[row.index-j];
            double w=row.weight/std::hypot(d,.0001);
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
        for (int i=0; i<count; ++i) {
            z[i] = std::clamp(values[i] + lam[i] / rho, raw[i] - limit, raw[i] + limit);
            lam[i] += rho * (values[i] - z[i]);
        }
        if (pass == 5 || pass == 10 || pass == 15) rho *= 3.0;
    }
    for (int i=0; i<count; ++i) {
        values[i] = std::clamp(values[i], raw[i] - limit, raw[i] + limit);
    }
}
}
