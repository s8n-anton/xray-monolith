#pragma once
#include <cstdint>
#include <tuple>

namespace gra_trees
{
    inline thread_local bool drawing_sun = false;
    using id = std::uintptr_t;
    struct key
    {
        id pass, vb, ib, declaration;
        unsigned stride, base, vertices, first, triangles, progressive;
        auto fields() const
        {
            return std::tie(pass, vb, ib, declaration, stride, base, vertices, first, triangles, progressive);
        }
    };
}

struct ID3D11VertexShader;
class FTreeVisual;
namespace gra_temporal
{
    constexpr unsigned tree_limit = 64;
    bool CanDrawTrees(ID3D11VertexShader *shader);
    bool DrawTrees(ID3D11VertexShader *shader, FTreeVisual *const *trees, unsigned count, float lod);
}
