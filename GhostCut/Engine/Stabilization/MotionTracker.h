#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct GCMotionTracker GCMotionTracker;
GCMotionTracker *GCTrackerCreate(void);
void GCTrackerDestroy(GCMotionTracker *tracker);
int GCRefineAxis(const double *times, const double *raw, double *values, int count, double smooth, double budget);
// Centered similarity step. Translation uses frame height as the unit for both axes.
typedef struct {
    double x, y, angle, logScale;
    // Centered homography, both axes normalized to unit extent. h22 = 1.
    double h00, h01, h02, h10, h11, h12, h20, h21;
    int projective;
} GCSimilarity;
// Pass the unrotated 8-bit luma plane. Deltas are fractions of source dimensions.
// 1 = measured, 0 = first frame or lost track, -1 = error.
int GCTrack(GCMotionTracker *tracker, const uint8_t *data, int width, int height,
            int stride, double *dx, double *dy, GCSimilarity *similarity);
#ifdef __cplusplus
}
#endif
