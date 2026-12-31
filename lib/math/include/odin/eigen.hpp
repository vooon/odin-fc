// SPDX-License-Identifier: Apache-2.0
//
// Eigen on the vectors of our messages, without copying: view() of a field is
// an Eigen object that works in the field's own memory.
//
//     view(out.rate) = view(imu.gyro) - bias;
//
// Eigen's own types cannot be fields: they are not trivially copyable, and
// some want an alignment that differs between the two cores.
//
// Include this and not Eigen itself, so that its settings are the same
// everywhere: no heap (using it does not compile) and no streams. Store
// results in Eigen's types or through a view, not in `auto`: that would keep
// the formula instead of its value.

#pragma once

#define EIGEN_NO_MALLOC
#define EIGEN_NO_IO

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <Eigen/LU>

#include "odin/msg.hpp"

namespace odin {

using RowMatrix3f = Eigen::Matrix<float, 3, 3, Eigen::RowMajor>;
using RowMatrix3d = Eigen::Matrix<double, 3, 3, Eigen::RowMajor>;

#define ODIN_VIEW(Message, Type, first)                                                            \
    inline Eigen::Map<Type> view(msg::Message& v) { return Eigen::Map<Type>(&v.first); }           \
    inline Eigen::Map<const Type> view(const msg::Message& v) {                                    \
        return Eigen::Map<const Type>(&v.first);                                                   \
    }
ODIN_VIEW(Vector3f, Eigen::Vector3f, x)
ODIN_VIEW(Vector3d, Eigen::Vector3d, x)
ODIN_VIEW(Quaternionf, Eigen::Quaternionf, x)
ODIN_VIEW(Quaterniond, Eigen::Quaterniond, x)
ODIN_VIEW(Matrix3f, RowMatrix3f, m[0])
ODIN_VIEW(Matrix3d, RowMatrix3d, m[0])
#undef ODIN_VIEW

}  // namespace odin
