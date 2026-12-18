#pragma once

// Pure HiP matrix arithmetic shared by the model author and render
// sampler. No guest-memory, collection or scene registry dependency.
#include "ps2/vu.hpp"
#include <array>
#include <bit>
#include <cstdint>

namespace ps2::at1_model_transform {

using Vector = std::array<std::uint32_t,4>;
using Matrix = std::array<Vector,4>;

inline Vector transform(const Matrix &matrix,const Vector &vector) {
    using namespace vu::v4;
    u32x4 invalid{};
    auto lanes=mul(std::bit_cast<u32x4>(matrix[0]),splat(vector[0]),invalid);
    for(unsigned column=1;column<matrix.size();++column)
        lanes=madd(lanes,std::bit_cast<u32x4>(matrix[column]),splat(vector[column]),invalid);
    if(!tops(invalid))return std::bit_cast<Vector>(lanes);

    Vector result;
    for(unsigned lane=0;lane<result.size();++lane) {
        auto value=fp::mul(matrix[0][lane],vector[0]);
        for(unsigned column=1;column<matrix.size();++column)
            value=fp::add(value,fp::mul(matrix[column][lane],vector[column]));
        result[lane]=value;
    }
    return result;
}

inline Matrix compose(const Matrix &left,const Matrix &right) {
    return {transform(left,right[0]),transform(left,right[1]),transform(left,right[2]),transform(left,right[3])};
}

using FloatMatrix=std::array<std::array<float,4>,4>;
inline FloatMatrix compose_clip(const FloatMatrix &projection,const FloatMatrix &view) noexcept {
    return std::bit_cast<FloatMatrix>(compose(std::bit_cast<Matrix>(projection),std::bit_cast<Matrix>(view)));
}

} // namespace ps2::at1_model_transform
