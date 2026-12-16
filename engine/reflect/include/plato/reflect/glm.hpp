// How glaze reads and writes GLM types: vectors as [x, y, z], quaternions as
// [w, x, y, z] (the order of glm's constructor, dquat(w, x, y, z)).
//
// Included by every plato::reflect header, so these specializations are seen
// wherever a GLM type is serialized.
#pragma once

#include <plato/core/math.hpp>

#include <glaze/core/common.hpp>

template <glm::length_t L, class T, glm::qualifier Q>
    requires(L >= 2 && L <= 4)
struct glz::meta<glm::vec<L, T, Q>> {
    using V = glm::vec<L, T, Q>;
    static constexpr auto value = [] {
        if constexpr (L == 2) {
            return glz::array(&V::x, &V::y);
        } else if constexpr (L == 3) {
            return glz::array(&V::x, &V::y, &V::z);
        } else {
            return glz::array(&V::x, &V::y, &V::z, &V::w);
        }
    }();
};

template <class T, glm::qualifier Q>
struct glz::meta<glm::qua<T, Q>> {
    using V = glm::qua<T, Q>;
    static constexpr auto value = glz::array(&V::w, &V::x, &V::y, &V::z);
};
