#pragma once
#include "TemporalShaderSource.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstring>

namespace gra_temporal
{
// Operate on fully preprocessed material code. Keep the original declarations
// so unrelated uniforms retain their offsets. Both wind evaluations use the
// same instance, including when VertexSource has cloned the entry function.
inline bool TreeSource(const std::string &source, const std::string &entry, std::string &result)
{
    const auto tokens = Tokens(source);
    const auto functions = Functions(tokens);
    result = R"(
struct GRA_TreeData
{
    row_major float3x4 world;
    row_major float3x4 view;
    float4 scale, bias, sun;
};
cbuffer GRA_TreeBatch : register(b11) { GRA_TreeData gra_trees[64]; };
static uint gra_tree_index;
)";
    size_t cursor = 0;
    bool found = false, world = false;
    for (const auto &fn : functions)
    {
        size_t body = fn.parameters_end + 1;
        while (body < fn.end && tokens[body].value != "{") ++body;
        if (body >= fn.end) return false;
        if (tokens[fn.name].value == entry)
        {
            if (found || fn.parameters_end == fn.parameters + 1) return false;
            found = true;
            const size_t pos = tokens[fn.parameters_end].begin;
            result.append(source, cursor, pos - cursor);
            result += ", uint gra_tree_id : SV_InstanceID";
            cursor = tokens[body].end;
            result.append(source, pos, cursor - pos);
            result += "\ngra_tree_index = gra_tree_id;\n";
        }
        for (size_t i = body + 1; i < fn.end; ++i)
        {
            const auto &t = tokens[i];
            if (tokens[i-1].value == ".") continue;
            const char *member = nullptr;
            if (t.value == "m_xform") { member = "world"; world = true; }
            else if (t.value == "m_xform_v") member = "view";
            else if (t.value == "c_scale") member = "scale";
            else if (t.value == "c_bias") member = "bias";
            else if (t.value == "c_sun") member = "sun.xy";
            if (!member) continue;
            result.append(source, cursor, t.begin - cursor);
            result += "gra_trees[gra_tree_index].";
            result += member;
            cursor = t.end;
        }
    }
    result.append(source, cursor, std::string::npos);
    return found && world;
}

// Removing the last loose uniform can shift static_globals from b1 to b0.
// Pin the original slot, then validate every remaining binding by reflection.
inline void PinShadowGlobals(std::string &body, ID3D11ShaderReflection *original)
{
    D3D11_SHADER_INPUT_BIND_DESC d{};
    if (FAILED(original->GetResourceBindingDescByName("static_globals", &d)) || d.Type != D3D_SIT_CBUFFER)
        return;
    const auto tokens = Tokens(body);
    for (size_t i = 2; i < tokens.size(); ++i)
        if (tokens[i-2].value == "cbuffer" && tokens[i-1].value == "static_globals" && tokens[i].value == "{")
        {
            body.insert(tokens[i-1].end, " : register(b" + std::to_string(d.BindPoint) + ") ");
            return;
        }
}

inline bool TreeSignature(ID3D11ShaderReflection *base, ID3D11ShaderReflection *variant)
{
    D3D11_SHADER_DESC a{}, b{};
    if (FAILED(base->GetDesc(&a)) || FAILED(variant->GetDesc(&b)) ||
        a.InputParameters + 1 != b.InputParameters || a.OutputParameters != b.OutputParameters) return false;
    for (unsigned i = 0; i < a.BoundResources; ++i)
    {
        D3D11_SHADER_INPUT_BIND_DESC d{};
        if (FAILED(base->GetResourceBindingDesc(i, &d)) ||
            (d.Type == D3D_SIT_CBUFFER && d.BindPoint == 11)) return false;
    }
    // Refuse custom layouts and any unconverted read of a per-tree value.
    for (const char *name : {"m_xform", "m_xform_v", "c_scale", "c_bias", "c_sun"})
    {
        D3D11_SHADER_VARIABLE_DESC v{};
        if (SUCCEEDED(variant->GetVariableByName(name)->GetDesc(&v)) && (v.uFlags & D3D_SVF_USED)) return false;
        auto *variable = base->GetVariableByName(name);
        if (FAILED(variable->GetDesc(&v)) || !(v.uFlags & D3D_SVF_USED)) continue;
        D3D11_SHADER_TYPE_DESC type{};
        if (FAILED(variable->GetType()->GetDesc(&type)) || type.Type != D3D_SVT_FLOAT || type.Elements) return false;
        if (*name == 'm')
        {
            if (type.Class != D3D_SVC_MATRIX_ROWS || type.Rows != 3 || type.Columns != 4) return false;
        }
        else if (type.Class != D3D_SVC_VECTOR || type.Columns != (!strcmp(name, "c_sun") ? 2u : 4u))
            return false;
    }
    D3D11_SHADER_INPUT_BIND_DESC cb{};
    D3D11_SHADER_BUFFER_DESC layout{};
    if (FAILED(variant->GetResourceBindingDescByName("GRA_TreeBatch", &cb)) || cb.BindPoint != 11 ||
        cb.Type != D3D_SIT_CBUFFER ||
        FAILED(variant->GetConstantBufferByName(cb.Name)->GetDesc(&layout)) || layout.Size != 64 * 144)
        return false;
    for (unsigned i = 0; i < a.InputParameters + a.OutputParameters; ++i)
    {
        D3D11_SIGNATURE_PARAMETER_DESC x{}, y{};
        if (i < a.InputParameters)
        {
            if (FAILED(base->GetInputParameterDesc(i, &x)) || FAILED(variant->GetInputParameterDesc(i, &y)))
                return false;
        }
        else if (FAILED(base->GetOutputParameterDesc(i - a.InputParameters, &x)) ||
                 FAILED(variant->GetOutputParameterDesc(i - a.InputParameters, &y))) return false;
        if (strcmp(x.SemanticName, y.SemanticName) || x.SemanticIndex != y.SemanticIndex ||
            x.Register != y.Register || x.Mask != y.Mask || x.ComponentType != y.ComponentType ||
            x.SystemValueType != y.SystemValueType || x.SystemValueType == D3D_NAME_INSTANCE_ID) return false;
    }
    D3D11_SIGNATURE_PARAMETER_DESC extra{};
    return SUCCEEDED(variant->GetInputParameterDesc(a.InputParameters, &extra)) &&
           extra.SystemValueType == D3D_NAME_INSTANCE_ID;
}
} // namespace gra_temporal
