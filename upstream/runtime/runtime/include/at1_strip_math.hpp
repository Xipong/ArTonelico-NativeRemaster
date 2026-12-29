#pragma once
#include "ps2/vu_matrix.hpp"
#include "ps2/memory.hpp"

namespace ps2::strip_math {
// Source-author kernels operate on values, never architectural vector state.
// Load complete inputs first so in-place composition has the same result.
inline vu_math::Vec vector(unsigned at) {
    Reg128 value;ld128(at&~15u,value);
    return std::bit_cast<vu_math::Vec>(value);
}
inline vu_math::Mat matrix(unsigned at) {
    vu_math::Mat out;
    for(unsigned i=0;i<4;++i)out[i]=vector(at+16*i);
    return out;
}
inline void store(unsigned at,const vu_math::Vec &value) {
    Reg128 words;std::memcpy(words.w,value.data(),16);st128(at&~15u,words);
}
inline void store(unsigned at,const vu_math::Mat &value) {
    for(unsigned i=0;i<4;++i)store(at+16*i,value[i]);
}
inline void compose(unsigned destination,unsigned left,unsigned right) {
    store(destination,vu_math::multiply(matrix(left),matrix(right)));
}
inline void transform(unsigned destination,unsigned matrix_at,unsigned point_at) {
    store(destination,vu_math::transform(matrix(matrix_at),vector(point_at)));
}
inline void identity_column(unsigned at,unsigned column) {
    vu_math::Vec value{};value[column]=fp::kOne;store(at,value);
}
inline void identity(unsigned at) {
    vu_math::Mat out{};
    for(unsigned i=0;i<4;++i)out[i][i]=fp::kOne;
    store(at,out);
}
inline void add3(unsigned destination,unsigned first,unsigned second,bool subtract=false) {
    const auto a=vector(first),b=vector(second);
    auto out=subtract?vu_math::sub(a,b):vu_math::add(a,b);
    out[3]=a[3];store(destination,out);
}
inline void cross3(unsigned destination,unsigned first,unsigned second) {
    store(destination,vu_math::cross3(vector(first),vector(second)));
}
inline void scale3(unsigned destination,unsigned source,unsigned scale) {
    const auto in=vector(source);auto out=vu_math::scale(in,scale);
    out[3]=in[3];store(destination,out);
}
inline unsigned length3(unsigned source) {
    const auto in=vector(source);return fp::sqrt(vu_math::dot3(in,in));
}
} // namespace ps2::strip_math
