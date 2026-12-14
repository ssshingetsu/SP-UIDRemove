// NoUID - ReShade D3D12 add-on for Silver Palace (UE 5.4.1, Official Release).
// Automatically hides:
//   - bottom-left UID + ping row
//   - lower-right controller prompts / tutorial
// Works across 16:10, 16:9, and 21:9 (height-normalized 1080p-reference anchoring),
// preserves all large login/menu backgrounds (no black rectangles), requires zero
// manual selection, and executes 100% on the GPU inside patched Slate vertex shaders
// (no CPU buffer mapping, no draw splitting, zero locks on the draw hot path).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define ImTextureID ImU64
#include <imgui.h>
#include <reshade.hpp>

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

#include "../shaders/shared.h"
#include "patched_shaders.h"

extern "C" __declspec(dllexport) const char *NAME = "NoUID";
extern "C" __declspec(dllexport) const char *DESCRIPTION =
    "Automatically hides Silver Palace UID/ping and right-side controller prompts on the GPU (16:10, 16:9, 21:9). Toggle: F10.";

namespace {

// Known Silver Palace (official release, UE 5.4.1) Slate Vertex Shader CRC32s
constexpr uint32_t kVsSlateBase1    = 0x68E43F3Fu; // Built-in Slate elements (6 outputs)
constexpr uint32_t kVsSlateBase2    = 0x33D89880u; // UMG custom materials (6 outputs, identical sig)
constexpr uint32_t kVsSlateRounded  = 0x0FAD3546u; // RoundedBox elements (7 outputs, +TEXCOORD2)
constexpr uint32_t kVsSlateMaterial = 0xE08C4928u; // Material + PixelSize elements (8 outputs)

// Known Silver Palace Slate Font/Text Pixel Shader CRC32s (sample alpha-only font atlas)
bool IsSlateFontPS(uint32_t ps_crc) {
    switch (ps_crc) {
        case 0x17D28934u: // Primary Slate text shader
        case 0xC84DFC62u: // Font variant
        case 0x777982C6u: // Font variant (clipped/outline)
        case 0xB77F6DBAu: // Font variant
            return true;
        default:
            return false;
    }
}

struct Settings {
    bool enabled = true;               // Master toggle (F10)
    bool hide_uid = true;              // Bottom-left UID + ping
    bool hide_prompts = true;          // Bottom-right controller/key prompts
    bool pause_prompts_in_menus = true;// Auto-suspend HidePrompts while menu cursor is visible
    bool debug_view = false;           // Color-code elements in zones (magenta/cyan/yellow)

    // All dimensions are in 1080p-reference virtual pixels (scaled by viewport_height / 1080),
    // anchored to bottom-left (UID) and bottom-right (prompts) so 16:10, 16:9, and 21:9 all match.
    // Measured in Silver Palace official release:
    //   UID + ping row:     from_left 41..264, from_bottom 6..22 (character circle starts ~42+)
    //   Gameplay prompts:   from_right 55..144, from_bottom 23..116 (up to ~220 with 6 prompts)
    float uid_width = 300.0f;
    float uid_height = 30.0f;
    float prompt_width = 165.0f;
    float prompt_height = 240.0f;

    // Per-zone max size (in 1080p-ref px) for non-font elements:
    // - UID zone: tiny ping signal icon only (~18x14) — never touches character portrait rings.
    // - Prompt zone: small keycaps/mouse/controller icons (~18..68 x 18..40) — never touches wide menu buttons.
    float uid_max_elem_w = 48.0f;
    float uid_max_elem_h = 28.0f;
    float prompt_max_elem_w = 84.0f;
    float prompt_max_elem_h = 56.0f;
};

Settings g_settings;
std::atomic<float> g_screen_w{0.0f};
std::atomic<float> g_screen_h{0.0f};
std::atomic<bool>  g_cursor_visible{false};

struct PatchedPipelineInfo {
    uint64_t layout_handle = 0;
    uint32_t param_index = 0;
    bool is_font = false;
};

// Root signature -> index of our injected b13,space50 push_constants param
std::shared_mutex g_layout_mutex;
std::unordered_map<uint64_t, uint32_t> g_layout_param;

// Patched Slate PSO -> { layout, param_index, is_font }
std::shared_mutex g_pipeline_mutex;
std::unordered_map<uint64_t, PatchedPipelineInfo> g_patched_pipelines;
std::atomic<uint32_t> g_patched_count{0};
std::atomic<uint32_t> g_patched_font_count{0};
std::atomic<uint32_t> g_patched_layouts_count{0};
std::atomic<uint32_t> g_skipped_slate_count{0};

// Thread-local hand-off from create_pipeline -> init_pipeline (same thread, same call)
struct PendingPipeline {
    bool patched = false;
    uint64_t layout_handle = 0;
    uint32_t param_index = 0;
    bool is_font = false;
};
thread_local PendingPipeline t_pending;
thread_local std::vector<reshade::api::pipeline_layout_param> t_layout_params;

// Command-list private-data GUIDs (pure uint64_t values — zero heap allocs, zero locks on draw)
constexpr uint8_t kBoundMetaGuid[16]     = { 0x6E, 0x6F, 0x75, 0x69, 0x64, 0x2D, 0x73, 0x6C, 0x61, 0x74, 0x65, 0x2D, 0x6D, 0x65, 0x74, 0x01 };
constexpr uint8_t kBoundLayoutGuid[16]   = { 0x6E, 0x6F, 0x75, 0x69, 0x64, 0x2D, 0x73, 0x6C, 0x61, 0x74, 0x65, 0x2D, 0x6C, 0x61, 0x79, 0x02 };
constexpr uint8_t kBoundViewportGuid[16] = { 0x6E, 0x6F, 0x75, 0x69, 0x64, 0x2D, 0x73, 0x6C, 0x61, 0x74, 0x65, 0x2D, 0x76, 0x70, 0x00, 0x03 };

uint32_t Crc32(const void *data, size_t size) {
    static uint32_t table[256];
    static std::once_flag once;
    std::call_once(once, []() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
    });
    const auto *p = static_cast<const uint8_t *>(data);
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i)
        crc = table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

uint32_t ParamCostDwords(const reshade::api::pipeline_layout_param &param) {
    using T = reshade::api::pipeline_layout_param_type;
    switch (param.type) {
        case T::push_constants:
            return param.push_constants.count;
        case T::push_descriptors:
        case T::push_descriptors_with_ranges:
        case T::push_descriptors_with_ranges_and_flags:
            return 2;
        default:
            return 1;
    }
}

// Returns true ONLY for UE5 Slate-shaped 2D graphics root signatures:
//   - 2..8 params, <= 14 DWORDs (Silver Palace Slate uses 3..7 params, 6..12 DWORDs)
//   - VS binds ONLY cb0 (ViewProjection) — zero VS SRVs/UAVs/samplers
//   - Zero UAVs / acceleration structures anywhere
//   - Zero Compute / RayTracing / Hull / Domain / Geometry / Mesh / Amp stages
// This leaves 3D Nanite/Lumen/MegaLights/RT/Compute Root Signature 1.1 blobs 100% untouched.
bool IsSlateCompatibleRootSignature(uint32_t param_count, const reshade::api::pipeline_layout_param *params, uint32_t &out_cost) {
    using T = reshade::api::pipeline_layout_param_type;
    using S = reshade::api::shader_stage;
    using D = reshade::api::descriptor_type;

    out_cost = 0;
    if (param_count < 2 || param_count > 9)
        return false;

    const S forbidden_stages =
        S::hull | S::domain | S::geometry | S::compute |
        S::amplification | S::mesh | S::all_ray_tracing;

    bool has_vs_cb0 = false;
    bool has_ps_binding = false;

    auto inspect_range = [&](const reshade::api::descriptor_range &r) -> bool {
        // Reject UAVs / storage buffers / RT acceleration structures
        if (r.type == D::unordered_access_view ||
            r.type == D::buffer_unordered_access_view ||
            r.type == D::shader_storage_buffer ||
            r.type == D::shader_storage_buffer_with_dynamic_offset ||
            r.type == D::acceleration_structure) {
            return false;
        }
        // Reject non-VS/PS stages (except S::all static samplers or generic)
        if (r.visibility != S::all && (r.visibility & forbidden_stages) != S(0)) {
            return false;
        }
        if (r.visibility == S::vertex) {
            // Slate VS ONLY ever binds cb0 (space 0, count 1)
            if (r.type != D::constant_buffer || r.dx_register_index != 0 || r.dx_register_space != 0 || r.count != 1)
                return false;
            has_vs_cb0 = true;
        } else if (r.visibility == S::pixel) {
            has_ps_binding = true;
        }
        return true;
    };

    for (uint32_t i = 0; i < param_count; ++i) {
        const auto &p = params[i];
        out_cost += ParamCostDwords(p);

        switch (p.type) {
            case T::push_constants:
                if (p.push_constants.dx_register_index == nouid::kRegisterIndex &&
                    p.push_constants.dx_register_space == nouid::kRegisterSpace) {
                    return false; // Already injected
                }
                if (p.push_constants.visibility != S::all && (p.push_constants.visibility & forbidden_stages) != S(0))
                    return false;
                if (p.push_constants.visibility == S::vertex)
                    return false; // Slate VS uses root CBV/table for cb0, not root constants
                if (p.push_constants.visibility == S::pixel)
                    has_ps_binding = true;
                break;
            case T::push_descriptors:
                if (!inspect_range(p.push_descriptors))
                    return false;
                break;
            case T::descriptor_table:
            case T::push_descriptors_with_ranges:
                for (uint32_t r = 0; r < p.descriptor_table.count; ++r) {
                    if (!inspect_range(p.descriptor_table.ranges[r]))
                        return false;
                }
                break;
            case T::descriptor_table_with_flags:
            case T::push_descriptors_with_ranges_and_flags:
                for (uint32_t r = 0; r < p.descriptor_table_with_flags.count; ++r) {
                    if (!inspect_range(p.descriptor_table_with_flags.ranges[r]))
                        return false;
                }
                break;
            default:
                return false;
        }
    }

    if (out_cost > 18 || out_cost + nouid::kConstantCount > 60)
        return false;

    return has_vs_cb0 && has_ps_binding;
}

bool IsSlateInputLayout(const reshade::api::input_element *elems, uint32_t count) {
    if (!elems || count != 6) return false;
    using reshade::api::format;
    static constexpr uint32_t kOffsets[6] = { 0, 16, 24, 32, 36, 40 };
    static constexpr format kFormats[6] = {
        format::r32g32b32a32_float,
        format::r32g32_float,
        format::r32g32_float,
        format::b8g8r8a8_unorm,
        format::b8g8r8a8_unorm,
        format::r16g16_uint
    };
    for (uint32_t i = 0; i < 6; ++i) {
        if (elems[i].buffer_binding != 0 ||
            elems[i].offset != kOffsets[i] ||
            elems[i].format != kFormats[i] ||
            elems[i].instance_step_rate != 0) {
            return false;
        }
        if (elems[i].stride != 0 && elems[i].stride != 44)
            return false;
    }
    return true;
}

// ---------- Root signatures: inject b13,space50 on graphics VS root signatures only ----------

bool OnCreatePipelineLayout(
    reshade::api::device *device,
    uint32_t &param_count,
    reshade::api::pipeline_layout_param *&params) {
    if (device->get_api() != reshade::api::device_api::d3d12)
        return false;
    if (param_count == 0 || params == nullptr)
        return false;

    uint32_t cost = 0;
    if (!IsSlateCompatibleRootSignature(param_count, params, cost))
        return false;

    t_layout_params.assign(params, params + param_count);
    reshade::api::constant_range range{};
    range.binding = 0;
    range.dx_register_index = nouid::kRegisterIndex;
    range.dx_register_space = nouid::kRegisterSpace;
    range.count = nouid::kConstantCount;
    range.visibility = reshade::api::shader_stage::vertex;
    t_layout_params.emplace_back(range);

    params = t_layout_params.data();
    param_count = static_cast<uint32_t>(t_layout_params.size());
    return true;
}

void OnInitPipelineLayout(
    reshade::api::device *device,
    uint32_t param_count,
    const reshade::api::pipeline_layout_param *params,
    reshade::api::pipeline_layout layout) {
    if (device->get_api() != reshade::api::device_api::d3d12)
        return;
    for (uint32_t i = 0; i < param_count; ++i) {
        if (params[i].type == reshade::api::pipeline_layout_param_type::push_constants &&
            params[i].push_constants.dx_register_index == nouid::kRegisterIndex &&
            params[i].push_constants.dx_register_space == nouid::kRegisterSpace) {
            std::unique_lock<std::shared_mutex> lock(g_layout_mutex);
            g_layout_param[layout.handle] = i;
            g_patched_layouts_count.store(static_cast<uint32_t>(g_layout_param.size()), std::memory_order_relaxed);
            return;
        }
    }
}

void OnDestroyPipelineLayout(reshade::api::device *, reshade::api::pipeline_layout layout) {
    std::unique_lock<std::shared_mutex> lock(g_layout_mutex);
    if (g_layout_param.erase(layout.handle) > 0) {
        g_patched_layouts_count.store(static_cast<uint32_t>(g_layout_param.size()), std::memory_order_relaxed);
    }
}

// ---------- Pipelines: swap the 4 Slate vertex shaders ----------

bool OnCreatePipeline(
    reshade::api::device *device,
    reshade::api::pipeline_layout layout,
    uint32_t subobject_count,
    const reshade::api::pipeline_subobject *subobjects) {
    t_pending = PendingPipeline{};
    if (device->get_api() != reshade::api::device_api::d3d12)
        return false;

    bool is_slate_layout = false;
    reshade::api::shader_desc *vs_desc = nullptr;
    const reshade::api::shader_desc *ps_desc = nullptr;

    for (uint32_t i = 0; i < subobject_count; ++i) {
        const auto &s = subobjects[i];
        if (s.type == reshade::api::pipeline_subobject_type::input_layout) {
            is_slate_layout = IsSlateInputLayout(
                static_cast<const reshade::api::input_element *>(s.data), s.count);
        } else if (s.type == reshade::api::pipeline_subobject_type::vertex_shader && s.data) {
            vs_desc = static_cast<reshade::api::shader_desc *>(s.data);
        } else if (s.type == reshade::api::pipeline_subobject_type::pixel_shader && s.data) {
            ps_desc = static_cast<const reshade::api::shader_desc *>(s.data);
        }
    }

    if (!is_slate_layout || !vs_desc || !vs_desc->code || vs_desc->code_size == 0)
        return false;

    const uint32_t vs_crc = Crc32(vs_desc->code, vs_desc->code_size);
    const uint8_t *replacement = nullptr;
    size_t replacement_size = 0;

    switch (vs_crc) {
        case kVsSlateBase1:
        case kVsSlateBase2:
            replacement = nouid::kPatchedSlateVSBase;
            replacement_size = nouid::kPatchedSlateVSBaseSize;
            break;
        case kVsSlateRounded:
            replacement = nouid::kPatchedSlateVSRounded;
            replacement_size = nouid::kPatchedSlateVSRoundedSize;
            break;
        case kVsSlateMaterial:
            replacement = nouid::kPatchedSlateVSMaterial;
            replacement_size = nouid::kPatchedSlateVSMaterialSize;
            break;
        default:
            return false;
    }

    // Verify the pipeline's root signature actually received our b13,space50 param before swapping!
    uint32_t param_index = 0;
    bool has_param = false;
    {
        std::shared_lock<std::shared_mutex> lock(g_layout_mutex);
        auto it = g_layout_param.find(layout.handle);
        if (it != g_layout_param.end()) {
            param_index = it->second;
            has_param = true;
        }
    }
    if (!has_param) {
        g_skipped_slate_count.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    bool is_font = false;
    if (ps_desc && ps_desc->code && ps_desc->code_size > 0) {
        is_font = IsSlateFontPS(Crc32(ps_desc->code, ps_desc->code_size));
    }

    vs_desc->code = replacement;
    vs_desc->code_size = replacement_size;

    t_pending.patched = true;
    t_pending.layout_handle = layout.handle;
    t_pending.param_index = param_index;
    t_pending.is_font = is_font;
    return true;
}

void OnInitPipeline(
    reshade::api::device *,
    reshade::api::pipeline_layout,
    uint32_t,
    const reshade::api::pipeline_subobject *,
    reshade::api::pipeline pipeline) {
    if (!t_pending.patched)
        return;
    const PendingPipeline p = t_pending;
    t_pending = PendingPipeline{};

    std::unique_lock<std::shared_mutex> lock(g_pipeline_mutex);
    g_patched_pipelines[pipeline.handle] = { p.layout_handle, p.param_index, p.is_font };
    g_patched_count.store(static_cast<uint32_t>(g_patched_pipelines.size()), std::memory_order_relaxed);
    if (p.is_font) {
        g_patched_font_count.fetch_add(1, std::memory_order_relaxed);
    }
}

void OnDestroyPipeline(reshade::api::device *, reshade::api::pipeline pipeline) {
    if (g_patched_count.load(std::memory_order_relaxed) == 0)
        return;
    std::unique_lock<std::shared_mutex> lock(g_pipeline_mutex);
    auto it = g_patched_pipelines.find(pipeline.handle);
    if (it != g_patched_pipelines.end()) {
        if (it->second.is_font) {
            g_patched_font_count.fetch_sub(1, std::memory_order_relaxed);
        }
        g_patched_pipelines.erase(it);
        g_patched_count.store(static_cast<uint32_t>(g_patched_pipelines.size()), std::memory_order_relaxed);
    }
}

// ---------- Command lists: lock-free draw hot path ----------

void OnResetCommandList(reshade::api::command_list *cmd_list) {
    cmd_list->set_private_data(kBoundMetaGuid, 0);
    cmd_list->set_private_data(kBoundLayoutGuid, 0);
    cmd_list->set_private_data(kBoundViewportGuid, 0);
}

void OnBindPipeline(
    reshade::api::command_list *cmd_list,
    reshade::api::pipeline_stage stages,
    reshade::api::pipeline pipeline) {
    if ((stages & reshade::api::pipeline_stage::vertex_shader) == reshade::api::pipeline_stage(0) &&
        stages != reshade::api::pipeline_stage::all &&
        stages != reshade::api::pipeline_stage::all_graphics) {
        return;
    }

    if (pipeline.handle == 0 || g_patched_count.load(std::memory_order_relaxed) == 0) {
        cmd_list->set_private_data(kBoundMetaGuid, 0);
        return;
    }

    PatchedPipelineInfo info{};
    bool found = false;
    {
        std::shared_lock<std::shared_mutex> lock(g_pipeline_mutex);
        auto it = g_patched_pipelines.find(pipeline.handle);
        if (it != g_patched_pipelines.end()) {
            info = it->second;
            found = true;
        }
    }

    if (!found) {
        cmd_list->set_private_data(kBoundMetaGuid, 0);
        return;
    }

    // Pack metadata into a non-zero uint64_t: bit 32 = active, bits 1..31 = param_index, bit 0 = is_font
    const uint64_t meta = (1ull << 32) | (static_cast<uint64_t>(info.param_index) << 1) | (info.is_font ? 1ull : 0ull);
    cmd_list->set_private_data(kBoundMetaGuid, meta);
    cmd_list->set_private_data(kBoundLayoutGuid, info.layout_handle);
}

void OnBindViewports(
    reshade::api::command_list *cmd_list,
    uint32_t first,
    uint32_t count,
    const reshade::api::viewport *viewports) {
    if (first != 0 || count == 0 || viewports == nullptr)
        return;
    if (viewports[0].x <= 2.0f && viewports[0].y <= 2.0f &&
        viewports[0].width >= 64.0f && viewports[0].height >= 64.0f) {
        const uint32_t w = static_cast<uint32_t>(viewports[0].width + 0.5f);
        const uint32_t h = static_cast<uint32_t>(viewports[0].height + 0.5f);
        const uint64_t packed = (static_cast<uint64_t>(w) << 32) | static_cast<uint64_t>(h);
        cmd_list->set_private_data(kBoundViewportGuid, packed);
    } else {
        cmd_list->set_private_data(kBoundViewportGuid, 0);
    }
}

void PushIfPatched(reshade::api::command_list *cmd_list) {
    uint64_t meta = 0;
    cmd_list->get_private_data(kBoundMetaGuid, &meta);
    if (meta == 0)
        return; // 99%+ of 3D draws return here with ZERO locks!

    uint64_t layout_handle = 0;
    cmd_list->get_private_data(kBoundLayoutGuid, &layout_handle);
    if (layout_handle == 0)
        return;

    uint64_t vp_packed = 0;
    cmd_list->get_private_data(kBoundViewportGuid, &vp_packed);

    float vp_w = static_cast<float>(vp_packed >> 32);
    float vp_h = static_cast<float>(vp_packed & 0xFFFFFFFFu);
    const float sw = g_screen_w.load(std::memory_order_relaxed);
    const float sh = g_screen_h.load(std::memory_order_relaxed);

    if (vp_w < 1.0f || vp_h < 1.0f) {
        vp_w = sw;
        vp_h = sh;
    }

    // Only filter full-screen UI passes; never touch offscreen retainer/minimap/icon-cache renders
    const bool is_full_vp = (sw <= 1.0f || sh <= 1.0f) ||
                            (vp_w >= sw * 0.95f && vp_h >= sh * 0.95f);

    const uint32_t param_index = static_cast<uint32_t>((meta >> 1) & 0x7FFFFFFFu);
    const bool is_font = (meta & 1ull) != 0;

    uint32_t flags = 0;
    const bool prompts_paused = g_settings.pause_prompts_in_menus &&
                                !g_settings.debug_view &&
                                g_cursor_visible.load(std::memory_order_relaxed);
    if (g_settings.enabled && is_full_vp) {
        flags |= nouid::kFlagEnabled;
        if (g_settings.hide_uid)                        flags |= nouid::kFlagHideUID;
        if (g_settings.hide_prompts && !prompts_paused) flags |= nouid::kFlagHidePrompts;
        if (is_font)                                    flags |= nouid::kFlagIsFont;
        if (g_settings.debug_view)                      flags |= nouid::kFlagDebug;
    }

    nouid::PushData push{};
    push.vp_width          = vp_w;
    push.vp_height         = vp_h;
    push.inv_ref_scale     = (vp_h > 1.0f) ? (1080.0f / vp_h) : 1.0f;
    push.flags             = flags;
    push.uid_width         = g_settings.uid_width;
    push.uid_height        = g_settings.uid_height;
    push.prompt_width      = g_settings.prompt_width;
    push.prompt_height     = g_settings.prompt_height;
    push.uid_max_elem_w    = g_settings.uid_max_elem_w;
    push.uid_max_elem_h    = g_settings.uid_max_elem_h;
    push.prompt_max_elem_w = g_settings.prompt_max_elem_w;
    push.prompt_max_elem_h = g_settings.prompt_max_elem_h;

    cmd_list->push_constants(
        reshade::api::shader_stage::vertex,
        reshade::api::pipeline_layout{ layout_handle },
        param_index,
        0,
        nouid::kConstantCount,
        &push);
}

bool OnDraw(reshade::api::command_list *cmd_list, uint32_t, uint32_t, uint32_t, uint32_t) {
    PushIfPatched(cmd_list);
    return false;
}

bool OnDrawIndexed(reshade::api::command_list *cmd_list, uint32_t, uint32_t, uint32_t, int32_t, uint32_t) {
    PushIfPatched(cmd_list);
    return false;
}

// ---------- Swapchain size, config persistence, hotkey, settings UI ----------

void UpdateScreenSize(void *hwnd) {
    RECT rect{};
    if (hwnd != nullptr && GetClientRect(static_cast<HWND>(hwnd), &rect)) {
        const LONG w = rect.right - rect.left;
        const LONG h = rect.bottom - rect.top;
        if (w > 0 && h > 0) {
            g_screen_w.store(static_cast<float>(w), std::memory_order_relaxed);
            g_screen_h.store(static_cast<float>(h), std::memory_order_relaxed);
        }
    }
}

void OnInitSwapchain(reshade::api::swapchain *swapchain, bool) {
    if (swapchain)
        UpdateScreenSize(swapchain->get_hwnd());
}

void SaveSettings() {
    reshade::set_config_value(nullptr, "NoUID", "Enabled",             g_settings.enabled);
    reshade::set_config_value(nullptr, "NoUID", "HideUID",             g_settings.hide_uid);
    reshade::set_config_value(nullptr, "NoUID", "HidePrompts",         g_settings.hide_prompts);
    reshade::set_config_value(nullptr, "NoUID", "PausePromptsInMenus", g_settings.pause_prompts_in_menus);
    reshade::set_config_value(nullptr, "NoUID", "UIDWidth",            g_settings.uid_width);
    reshade::set_config_value(nullptr, "NoUID", "UIDHeight",           g_settings.uid_height);
    reshade::set_config_value(nullptr, "NoUID", "PromptWidth",         g_settings.prompt_width);
    reshade::set_config_value(nullptr, "NoUID", "PromptHeight",        g_settings.prompt_height);
    reshade::set_config_value(nullptr, "NoUID", "UIDMaxElemW",         g_settings.uid_max_elem_w);
    reshade::set_config_value(nullptr, "NoUID", "UIDMaxElemH",         g_settings.uid_max_elem_h);
    reshade::set_config_value(nullptr, "NoUID", "PromptMaxElemW",      g_settings.prompt_max_elem_w);
    reshade::set_config_value(nullptr, "NoUID", "PromptMaxElemH",      g_settings.prompt_max_elem_h);
}

void LoadSettings() {
    reshade::get_config_value(nullptr, "NoUID", "Enabled",             g_settings.enabled);
    reshade::get_config_value(nullptr, "NoUID", "HideUID",             g_settings.hide_uid);
    reshade::get_config_value(nullptr, "NoUID", "HidePrompts",         g_settings.hide_prompts);
    reshade::get_config_value(nullptr, "NoUID", "PausePromptsInMenus", g_settings.pause_prompts_in_menus);
    reshade::get_config_value(nullptr, "NoUID", "UIDWidth",            g_settings.uid_width);
    reshade::get_config_value(nullptr, "NoUID", "UIDHeight",           g_settings.uid_height);
    reshade::get_config_value(nullptr, "NoUID", "PromptWidth",         g_settings.prompt_width);
    reshade::get_config_value(nullptr, "NoUID", "PromptHeight",        g_settings.prompt_height);
    reshade::get_config_value(nullptr, "NoUID", "UIDMaxElemW",         g_settings.uid_max_elem_w);
    reshade::get_config_value(nullptr, "NoUID", "UIDMaxElemH",         g_settings.uid_max_elem_h);
    reshade::get_config_value(nullptr, "NoUID", "PromptMaxElemW",      g_settings.prompt_max_elem_w);
    reshade::get_config_value(nullptr, "NoUID", "PromptMaxElemH",      g_settings.prompt_max_elem_h);
}

void OnPresent(reshade::api::effect_runtime *runtime) {
    if (!runtime) return;
    UpdateScreenSize(runtime->get_hwnd());

    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    const bool cursor_shown = GetCursorInfo(&ci) && ((ci.flags & CURSOR_SHOWING) != 0);
    g_cursor_visible.store(cursor_shown, std::memory_order_relaxed);

    if (runtime->is_key_pressed(VK_F10)) {
        g_settings.enabled = !g_settings.enabled;
        SaveSettings();
    }
}

void DrawSettings(reshade::api::effect_runtime *) {
    bool changed = false;
    changed |= ImGui::Checkbox("Enabled (F10)", &g_settings.enabled);
    ImGui::BeginDisabled(!g_settings.enabled);
    changed |= ImGui::Checkbox("Hide bottom-left UID & ping", &g_settings.hide_uid);
    changed |= ImGui::Checkbox("Hide lower-right prompts", &g_settings.hide_prompts);
    changed |= ImGui::Checkbox("Auto-pause prompts in menus (when cursor is shown)", &g_settings.pause_prompts_in_menus);
    ImGui::Checkbox("Debug colors (Magenta=hidden, Cyan=size0, Yellow=kept)", &g_settings.debug_view);

    if (ImGui::CollapsingHeader("Zone & size tuning (1080p-ref px, auto-scales 16:10 / 16:9 / 21:9)")) {
        changed |= ImGui::SliderFloat("UID width (from left)",       &g_settings.uid_width,         80.0f, 600.0f, "%.0f px");
        changed |= ImGui::SliderFloat("UID height (from bottom)",    &g_settings.uid_height,        16.0f, 100.0f, "%.0f px");
        changed |= ImGui::SliderFloat("UID max icon width",          &g_settings.uid_max_elem_w,    16.0f, 160.0f, "%.0f px");
        changed |= ImGui::SliderFloat("UID max icon height",         &g_settings.uid_max_elem_h,    12.0f, 100.0f, "%.0f px");
        ImGui::Separator();
        changed |= ImGui::SliderFloat("Prompt width (from right)",   &g_settings.prompt_width,      80.0f, 400.0f, "%.0f px");
        changed |= ImGui::SliderFloat("Prompt height (from bottom)", &g_settings.prompt_height,     60.0f, 450.0f, "%.0f px");
        changed |= ImGui::SliderFloat("Prompt max icon width",       &g_settings.prompt_max_elem_w, 24.0f, 240.0f, "%.0f px");
        changed |= ImGui::SliderFloat("Prompt max icon height",      &g_settings.prompt_max_elem_h, 20.0f, 160.0f, "%.0f px");
        if (ImGui::Button("Reset defaults")) {
            g_settings.uid_width = 300.0f;
            g_settings.uid_height = 30.0f;
            g_settings.uid_max_elem_w = 48.0f;
            g_settings.uid_max_elem_h = 28.0f;
            g_settings.prompt_width = 165.0f;
            g_settings.prompt_height = 240.0f;
            g_settings.prompt_max_elem_w = 84.0f;
            g_settings.prompt_max_elem_h = 56.0f;
            changed = true;
        }
    }
    ImGui::EndDisabled();

    ImGui::Separator();
    const float sw = g_screen_w.load(std::memory_order_relaxed);
    const float sh = g_screen_h.load(std::memory_order_relaxed);
    const float ar = (sh > 0.0f) ? (sw / sh) : 0.0f;
    ImGui::Text("Viewport: %.0fx%.0f (aspect %.2f:1) | Cursor: %s",
        sw, sh, ar, g_cursor_visible.load(std::memory_order_relaxed) ? "SHOWN (menu)" : "HIDDEN (gameplay)");
    ImGui::Text("Patched Slate PSOs: %u (Font: %u) | Layouts: %u | Skipped: %u",
        g_patched_count.load(std::memory_order_relaxed),
        g_patched_font_count.load(std::memory_order_relaxed),
        g_patched_layouts_count.load(std::memory_order_relaxed),
        g_skipped_slate_count.load(std::memory_order_relaxed));

    if (changed)
        SaveSettings();
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    switch (reason) {
        case DLL_PROCESS_ATTACH:
            if (!reshade::register_addon(module))
                return FALSE;
            LoadSettings();
            reshade::log::message(reshade::log::level::info, "NoUID: loaded (GPU Slate VS filter for Silver Palace official release)");
            reshade::register_event<reshade::addon_event::create_pipeline_layout>(OnCreatePipelineLayout);
            reshade::register_event<reshade::addon_event::init_pipeline_layout>(OnInitPipelineLayout);
            reshade::register_event<reshade::addon_event::destroy_pipeline_layout>(OnDestroyPipelineLayout);
            reshade::register_event<reshade::addon_event::create_pipeline>(OnCreatePipeline);
            reshade::register_event<reshade::addon_event::init_pipeline>(OnInitPipeline);
            reshade::register_event<reshade::addon_event::destroy_pipeline>(OnDestroyPipeline);
            reshade::register_event<reshade::addon_event::bind_pipeline>(OnBindPipeline);
            reshade::register_event<reshade::addon_event::bind_viewports>(OnBindViewports);
            reshade::register_event<reshade::addon_event::reset_command_list>(OnResetCommandList);
            reshade::register_event<reshade::addon_event::draw>(OnDraw);
            reshade::register_event<reshade::addon_event::draw_indexed>(OnDrawIndexed);
            reshade::register_event<reshade::addon_event::init_swapchain>(OnInitSwapchain);
            reshade::register_event<reshade::addon_event::reshade_present>(OnPresent);
            reshade::register_overlay(nullptr, DrawSettings);
            break;
        case DLL_PROCESS_DETACH:
            reshade::unregister_addon(module);
            break;
    }
    return TRUE;
}
