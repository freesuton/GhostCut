import QtQuick

// Camera coordinates are normalized to the source rectangle. Position and
// animated framing are applied by the parent after clipping the warped layer.
Matrix4x4 {
    required property Item surface
    required property var coefficients
    matrix: {
        const m=coefficients, w=surface.width, h=surface.height
        if (m?.length!==9 || !(w>0 && h>0)) return Qt.matrix4x4()
        return Qt.matrix4x4(m[0], m[1]*w/h, 0, m[2]*w,
                            m[3]*h/w, m[4], 0, m[5]*h,
                            0, 0, 1, 0,
                            m[6]/w, m[7]/h, 0, m[8])
    }
}
