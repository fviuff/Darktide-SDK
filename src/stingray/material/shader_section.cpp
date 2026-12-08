#include "stingray/material/shader_section.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace dtglb::stingray::material {
namespace {

// Layout (game exe: shader resource load checks version 0x2d, material loader FUN_1402f4e60; shader_data and device_data readers):
//   header (12 u32: version, name, contexts offset + count, conditions offset, default data offset,
//   render config offset + count, shader_data offset + size, device_data offset + size)
//   | contexts | condition bytecode | render config ids (u64) | shader_data | pad 4 | device_data | pad 4
//   | default data block (to the end).
constexpr std::size_t kHeaderWords = 12;

struct Reader {
    const std::vector<std::uint8_t>& bytes;
    std::size_t pos;
    std::size_t end;
    bool ok = true;

    bool take(void* out, std::size_t n) {
        if (!ok || pos > end || n > end - pos) { ok = false; std::memset(out, 0, n); return false; }
        std::memcpy(out, bytes.data() + pos, n);
        pos += n;
        return true;
    }
    std::uint32_t u32() { std::uint32_t v; take(&v, 4); return v; }
    std::uint64_t u64() { std::uint64_t v; take(&v, 8); return v; }
    std::uint8_t u8() { std::uint8_t v; take(&v, 1); return v; }
    // element count guard: every element takes at least `min_size` bytes
    std::uint32_t count(std::size_t min_size) {
        const auto n = u32();
        if (ok && n > (end - pos) / min_size) ok = false;
        return ok ? n : 0;
    }
    template <std::size_t N> std::vector<std::array<std::uint32_t, N>> words() {
        std::vector<std::array<std::uint32_t, N>> out(count(4 * N));
        for (auto& item : out) for (auto& w : item) w = u32();
        return out;
    }
    std::vector<std::uint8_t> raw(std::size_t n) {
        if (!ok || n > end - pos) { ok = false; return {}; }
        std::vector<std::uint8_t> out(bytes.begin() + static_cast<std::ptrdiff_t>(pos),
                                      bytes.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
        return out;
    }
};

std::vector<RenderState> read_states(Reader& r) {
    std::vector<RenderState> out(r.count(13));
    for (auto& s : out) { s.key = r.u32(); s.kind = r.u8(); s.value = r.u32(); s.extra = r.u32(); }
    return out;
}

ShaderVariant read_variant(Reader& r) {
    ShaderVariant v;
    v.bytecode = r.raw(r.u32());
    v.compression = r.u32();
    v.size = r.u32();
    v.hash = r.u64();
    for (auto& list : v.constant_buffers) list = r.words<6>();
    for (auto& list : v.resources) list = r.words<7>();
    v.static_samplers = r.words<4>();
    v.inputs = r.words<3>();
    v.sampler_arrays = r.words<4>();
    return v;
}

ShaderPass read_pass(Reader& r) {
    ShaderPass p;
    p.render_states = read_states(r);
    p.sampler_states.resize(r.count(8));
    for (auto& s : p.sampler_states) { s.name = r.u32(); s.states = read_states(r); }
    for (auto& stage : p.stages) {
        stage.resize(r.count(20));
        for (auto& v : stage) v = read_variant(r);
    }
    p.records16 = r.words<4>();
    for (auto& w : p.words) w = r.u32();
    p.stream_out = r.words<5>();
    return p;
}

struct Writer {
    std::vector<std::uint8_t> out;
    void u32(std::uint32_t v) { const auto* b = reinterpret_cast<const std::uint8_t*>(&v); out.insert(out.end(), b, b + 4); }
    void u64(std::uint64_t v) { const auto* b = reinterpret_cast<const std::uint8_t*>(&v); out.insert(out.end(), b, b + 8); }
    void u8(std::uint8_t v) { out.push_back(v); }
    void raw(const std::vector<std::uint8_t>& v) { out.insert(out.end(), v.begin(), v.end()); }
    template <std::size_t N> void words(const std::vector<std::array<std::uint32_t, N>>& list) {
        u32(static_cast<std::uint32_t>(list.size()));
        for (const auto& item : list) for (const auto w : item) u32(w);
    }
    void pad4() { out.resize((out.size() + 3) & ~std::size_t{3}, 0); }
    std::uint32_t size() const { return static_cast<std::uint32_t>(out.size()); }
};

void write_states(Writer& w, const std::vector<RenderState>& states) {
    w.u32(static_cast<std::uint32_t>(states.size()));
    for (const auto& s : states) { w.u32(s.key); w.u8(s.kind); w.u32(s.value); w.u32(s.extra); }
}

void write_pass(Writer& w, const ShaderPass& p) {
    write_states(w, p.render_states);
    w.u32(static_cast<std::uint32_t>(p.sampler_states.size()));
    for (const auto& s : p.sampler_states) { w.u32(s.name); write_states(w, s.states); }
    for (const auto& stage : p.stages) {
        w.u32(static_cast<std::uint32_t>(stage.size()));
        for (const auto& v : stage) {
            w.u32(static_cast<std::uint32_t>(v.bytecode.size()));
            w.raw(v.bytecode);
            w.u32(v.compression);
            w.u32(v.size);
            w.u64(v.hash);
            for (const auto& list : v.constant_buffers) w.words(list);
            for (const auto& list : v.resources) w.words(list);
            w.words(v.static_samplers);
            w.words(v.inputs);
            w.words(v.sampler_arrays);
        }
    }
    w.words(p.records16);
    for (const auto word : p.words) w.u32(word);
    w.words(p.stream_out);
}

void read_shader_data(Reader& d, std::vector<ShaderData>& out) {
    out.resize(d.count(24));
    for (auto& e : out) {
        e.name = d.u32();
        e.resource_size = d.u32();
        e.resources = d.words<4>();
        e.constant_buffers.resize(d.count(12));
        for (auto& cb : e.constant_buffers) { cb.variables = d.words<5>(); cb.size = d.u32(); cb.offset = d.u32(); }
        e.records = d.words<7>();
        e.passes.resize(d.count(17));
        for (auto& p : e.passes) { p.layer = d.u32(); p.sort_key = d.u64(); p.instanced = d.u8(); p.branch_key = d.u32(); }
        e.tail[0] = d.u32();
        e.tail[1] = d.u32();
    }
}

void write_shader_data(Writer& w, const std::vector<ShaderData>& data) {
    w.u32(static_cast<std::uint32_t>(data.size()));
    for (const auto& e : data) {
        w.u32(e.name);
        w.u32(e.resource_size);
        w.words(e.resources);
        w.u32(static_cast<std::uint32_t>(e.constant_buffers.size()));
        for (const auto& cb : e.constant_buffers) { w.words(cb.variables); w.u32(cb.size); w.u32(cb.offset); }
        w.words(e.records);
        w.u32(static_cast<std::uint32_t>(e.passes.size()));
        for (const auto& p : e.passes) { w.u32(p.layer); w.u64(p.sort_key); w.u8(p.instanced); w.u32(p.branch_key); }
        w.u32(e.tail[0]);
        w.u32(e.tail[1]);
    }
}

void read_device_data(Reader& v, std::vector<DeviceShader>& out) {
    out.resize(v.count(8));
    for (auto& shader : out) {
        shader.groups.resize(v.count(4));
        for (auto& group : shader.groups) {
            group.resize(v.count(40));
            for (auto& pass : group) pass = read_pass(v);
        }
        shader.tail = v.u32();
    }
}

void write_device_data(Writer& w, const std::vector<DeviceShader>& data) {
    w.u32(static_cast<std::uint32_t>(data.size()));
    for (const auto& shader : data) {
        w.u32(static_cast<std::uint32_t>(shader.groups.size()));
        for (const auto& group : shader.groups) {
            w.u32(static_cast<std::uint32_t>(group.size()));
            for (const auto& pass : group) write_pass(w, pass);
        }
        w.u32(shader.tail);
    }
}

std::string hex(std::uint64_t value, int digits) {
    char text[24];
    std::snprintf(text, sizeof(text), "%0*llx", digits, static_cast<unsigned long long>(value));
    return text;
}

json::Value number(double value) { return json::Value::of(value); }

template <std::size_t N> json::Value word_list(const std::vector<std::array<std::uint32_t, N>>& list, bool name_first) {
    auto out = json::Value::array();
    for (const auto& item : list) {
        auto entry = json::Value::array();
        for (std::size_t i = 0; i < N; ++i)
            entry.push(i == 0 && name_first ? json::Value::of("#" + hex(item[i], 8)) : number(item[i]));
        out.push(std::move(entry));
    }
    return out;
}

} // namespace

bool decode_shader_section(const std::vector<std::uint8_t>& bytes, ShaderSection& out, std::string& error) {
    if (bytes.size() < kHeaderWords * 4) { error = "shader section is shorter than its header"; return false; }
    std::array<std::uint32_t, kHeaderWords> h{};
    std::memcpy(h.data(), bytes.data(), sizeof(h));
    const auto [version, name, contexts_offset, contexts, conditions_offset, default_offset, render_config_offset,
                render_configs, data_offset, data_size, device_offset, device_size] = h;
    if (version != 0x2d) { error = "shader section version " + std::to_string(version) + " (expected 45)"; return false; }
    const auto size = bytes.size();
    if (!(contexts_offset <= conditions_offset && conditions_offset <= render_config_offset &&
          render_config_offset <= size && data_offset <= size && data_size <= size - data_offset &&
          device_offset <= size && device_size <= size - device_offset && default_offset <= size &&
          render_configs <= (size - render_config_offset) / 8 && contexts <= (conditions_offset - contexts_offset) / 12)) {
        error = "shader section offsets point outside the section"; return false;
    }
    ShaderSection s;
    s.version = version;
    s.name = name;
    Reader r{bytes, contexts_offset, conditions_offset};
    s.contexts.resize(contexts);
    for (auto& c : s.contexts) {
        c.name = r.u32();
        c.reserved = r.u32();
        c.shaders = r.words<2>();
    }
    if (!r.ok || r.pos != conditions_offset) { error = "shader contexts do not end where the conditions start"; return false; }
    s.conditions.assign(bytes.begin() + conditions_offset, bytes.begin() + render_config_offset);
    s.render_config.resize(render_configs);
    std::memcpy(s.render_config.data(), bytes.data() + render_config_offset, 8 * render_configs);

    Reader d{bytes, data_offset, data_offset + data_size};
    read_shader_data(d, s.shader_data);
    if (!d.ok || d.pos != data_offset + data_size) { error = "shader_data does not parse to its size"; return false; }

    Reader v{bytes, device_offset, device_offset + device_size};
    read_device_data(v, s.device_data);
    if (!v.ok || v.pos != device_offset + device_size) { error = "device_data does not parse to its size"; return false; }
    s.default_data.assign(bytes.begin() + default_offset, bytes.end());
    out = std::move(s);
    if (encode_shader_section(out) != bytes) { error = "shader section layout differs from the known one"; return false; }
    return true;
}

std::vector<std::uint8_t> encode_shader_section(const ShaderSection& s) {
    Writer w;
    w.out.resize(kHeaderWords * 4);
    const auto contexts_offset = w.size();
    for (const auto& c : s.contexts) { w.u32(c.name); w.u32(c.reserved); w.words(c.shaders); }
    const auto conditions_offset = w.size();
    w.raw(s.conditions);
    const auto render_config_offset = w.size();
    for (const auto id : s.render_config) w.u64(id);
    const auto data_offset = w.size();
    write_shader_data(w, s.shader_data);
    const auto data_size = w.size() - data_offset;
    w.pad4();
    const auto device_offset = w.size();
    write_device_data(w, s.device_data);
    const auto device_size = w.size() - device_offset;
    w.pad4();
    const auto default_offset = w.size();
    w.raw(s.default_data);
    const std::array<std::uint32_t, kHeaderWords> h{
        s.version, s.name, contexts_offset, static_cast<std::uint32_t>(s.contexts.size()), conditions_offset,
        default_offset, render_config_offset, static_cast<std::uint32_t>(s.render_config.size()), data_offset,
        data_size, device_offset, device_size};
    std::memcpy(w.out.data(), h.data(), sizeof(h));
    return std::move(w.out);
}

bool decode_shader_library_group(const std::vector<std::uint8_t>& body, ShaderLibraryGroup& out, std::string& error) {
    ShaderLibraryGroup g;
    Reader r{body, 0, body.size()};
    g.version = r.u32();
    if (r.ok && g.version != 0x6f) { error = "shader library group version " + std::to_string(g.version) + " (expected 111)"; return false; }
    g.libraries.resize(r.count(16));
    for (auto& library : g.libraries) {
        library.version = r.u32();
        if (r.ok && library.version != 0x6f) { error = "shader library version " + std::to_string(library.version) + " (expected 111)"; return false; }
        read_shader_data(r, library.shader_data);
        library.records.resize(r.count(4));
        for (auto& list : library.records) list = r.words<5>();
        library.lists.resize(r.count(4));
        for (auto& list : library.lists) {
            list.resize(r.count(4));
            for (auto& w : list) w = r.u32();
        }
        library.templates.resize(r.count(8));
        for (auto& t : library.templates) {
            t.name = r.u32();
            t.items.resize(r.count(8));
            for (auto& item : t.items) {
                item.name = r.u32();
                item.entries.resize(r.count(8));
                for (auto& [word, bytes] : item.entries) {
                    word = r.u32();
                    bytes = r.raw(r.u32());
                }
            }
        }
        read_device_data(r, library.device_data);
        if (!r.ok) break;
    }
    if (!r.ok) { error = "shader library group is truncated"; return false; }
    if (r.pos != body.size()) { error = "shader library group has " + std::to_string(body.size() - r.pos) + " bytes after its libraries"; return false; }
    out = std::move(g);
    if (encode_shader_library_group(out) != body) { error = "shader library group layout differs from the known one"; return false; }
    return true;
}

std::vector<std::uint8_t> encode_shader_library_group(const ShaderLibraryGroup& g) {
    Writer w;
    w.u32(g.version);
    w.u32(static_cast<std::uint32_t>(g.libraries.size()));
    for (const auto& library : g.libraries) {
        w.u32(library.version);
        write_shader_data(w, library.shader_data);
        w.u32(static_cast<std::uint32_t>(library.records.size()));
        for (const auto& list : library.records) w.words(list);
        w.u32(static_cast<std::uint32_t>(library.lists.size()));
        for (const auto& list : library.lists) {
            w.u32(static_cast<std::uint32_t>(list.size()));
            for (const auto word : list) w.u32(word);
        }
        w.u32(static_cast<std::uint32_t>(library.templates.size()));
        for (const auto& t : library.templates) {
            w.u32(t.name);
            w.u32(static_cast<std::uint32_t>(t.items.size()));
            for (const auto& item : t.items) {
                w.u32(item.name);
                w.u32(static_cast<std::uint32_t>(item.entries.size()));
                for (const auto& [word, bytes] : item.entries) {
                    w.u32(word);
                    w.u32(static_cast<std::uint32_t>(bytes.size()));
                    w.raw(bytes);
                }
            }
        }
        write_device_data(w, library.device_data);
    }
    return std::move(w.out);
}

json::Value describe_shader_variant(const ShaderVariant& v) {
    auto stage = json::Value::object();
    stage.set("compressed", number(static_cast<double>(v.bytecode.size())));
    stage.set("size", number(v.size));
    stage.set("hash", json::Value::of(hex(v.hash, 16)));
    stage.set("constant_buffers", word_list(v.constant_buffers[0], true));
    for (std::size_t list = 1; list < v.resources.size(); ++list) {
        static const char* names[] = {"", "srvs", "srv_arrays", "uavs", "uav_arrays"};
        if (!v.resources[list].empty()) stage.set(names[list], word_list(v.resources[list], true));
    }
    if (!v.static_samplers.empty()) stage.set("samplers", word_list(v.static_samplers, true));
    if (!v.sampler_arrays.empty()) stage.set("sampler_arrays", word_list(v.sampler_arrays, true));
    stage.set("inputs", word_list(v.inputs, true));
    return stage;
}

json::Value describe_shader_section(const ShaderSection& s) {
    auto root = json::Value::object();
    root.set("name", json::Value::of("#" + hex(s.name, 8)));
    auto contexts = json::Value::array();
    for (const auto& c : s.contexts) {
        auto context = json::Value::object();
        context.set("name", json::Value::of("#" + hex(c.name, 8)));
        auto shaders = json::Value::array();
        for (const auto& [shader, condition] : c.shaders) {
            auto entry = json::Value::object();
            entry.set("shader", json::Value::of("#" + hex(shader, 8)));
            if (condition != 0xffffffffu) entry.set("condition", number(condition));
            shaders.push(std::move(entry));
        }
        context.set("shaders", std::move(shaders));
        contexts.push(std::move(context));
    }
    root.set("contexts", std::move(contexts));
    root.set("condition_bytes", number(static_cast<double>(s.conditions.size())));
    static const char* stage_names[] = {"vertex", "domain", "hull", "geometry", "pixel", "compute"};
    auto shaders = json::Value::array();
    for (std::size_t i = 0; i < s.shader_data.size(); ++i) {
        const auto& e = s.shader_data[i];
        auto shader = json::Value::object();
        shader.set("name", json::Value::of("#" + hex(e.name, 8)));
        auto passes = json::Value::array();
        for (std::size_t p = 0; p < e.passes.size(); ++p) {
            auto pass = json::Value::object();
            pass.set("layer", json::Value::of("#" + hex(e.passes[p].layer, 8)));
            const ShaderPass* device = nullptr;
            for (const auto& d : s.device_data)
                if (i < d.groups.size() && p < d.groups[i].size()) device = &d.groups[i][p];
            if (device) {
                pass.set("render_states", number(static_cast<double>(device->render_states.size())));
                for (std::size_t k = 0; k < device->stages.size(); ++k)
                    for (const auto& v : device->stages[k]) pass.set(stage_names[k], describe_shader_variant(v));
            }
            passes.push(std::move(pass));
        }
        shader.set("passes", std::move(passes));
        shaders.push(std::move(shader));
    }
    root.set("shaders", std::move(shaders));
    return root;
}


// header u16 version (1), u16 instruction count, u16 instruction offset, u16 constant count; u32 constants at +8;
// u16 instructions: 0x2000 push, 0x0000 call (argument count; the name is pushed last), 0x4000 compare (0 = equals
// the operand, else an operator), 0x6000 jump when the top is zero, 0x8000 end; 0x1000 marks an immediate operand
std::optional<bool> evaluate_condition(const std::vector<std::uint8_t>& conditions, std::uint32_t offset,
                                       const ConditionIntrinsic& intrinsic) {
    const auto u16 = [&](std::size_t at, std::uint16_t& v) {
        if (at + 2 > conditions.size()) return false;
        std::memcpy(&v, conditions.data() + at, 2);
        return true;
    };
    std::uint16_t version = 0, count = 0, code = 0;
    if (!u16(offset, version) || !u16(offset + 2, count) || !u16(offset + 4, code) || version != 1) return std::nullopt;
    std::vector<std::optional<std::uint32_t>> stack;
    for (std::uint32_t i = 0; i < count;) {
        std::uint16_t word = 0;
        if (!u16(offset + code + 2ull * i, word)) return std::nullopt;
        const std::uint32_t op = word & 0xe000u, arg = word & 0xfffu;
        std::uint32_t operand = arg;
        if (!(word & 0x1000u)) {
            const std::size_t at = offset + 8ull + 4ull * arg;
            if (at + 4 > conditions.size()) return std::nullopt;
            std::memcpy(&operand, conditions.data() + at, 4);
        }
        if (op == 0x2000u) {
            stack.push_back(operand);
        } else if (op == 0x0000u) {
            if (stack.size() < operand + 1ull || !stack.back()) return std::nullopt;
            const std::uint32_t name = *stack.back();
            stack.pop_back();
            std::vector<std::uint32_t> arguments;
            for (std::size_t k = stack.size() - operand; k < stack.size(); ++k) {
                if (!stack[k]) return std::nullopt;
                arguments.push_back(*stack[k]);
            }
            stack.resize(stack.size() - operand);
            const auto answer = intrinsic(name, arguments);
            stack.push_back(answer ? std::optional<std::uint32_t>(*answer ? 1u : 0u) : std::nullopt);
        } else if (op == 0x4000u) {
            if (stack.empty()) return std::nullopt;
            if (arg == 0) {
                if (stack.back()) stack.back() = *stack.back() == operand ? 1u : 0u;
            } else {
                if (stack.size() < 2) return std::nullopt;
                const auto b = stack.back();
                stack.pop_back();
                auto& a = stack.back();
                if (arg == 7 && ((a && !*a) || (b && !*b))) a = 0u;            // and: one false is enough
                else if (arg == 8 && ((a && *a) || (b && *b))) a = 1u;         // or: one true is enough
                else if (!a || !b) a = std::nullopt;
                else {
                    const auto x = *a, y = *b;
                    bool r = false;
                    switch (arg) {
                    case 1: r = x < y; break;
                    case 2: r = x > y; break;
                    case 3: r = x <= y; break;
                    case 4: r = x >= y; break;
                    case 5: r = x == y; break;
                    case 6: r = x != y; break;
                    case 7: r = x && y; break;
                    case 8: r = x || y; break;
                    default: return std::nullopt;
                    }
                    a = r ? 1u : 0u;
                }
            }
        } else if (op == 0x6000u) {
            if (stack.empty() || !stack.back()) return std::nullopt;
            if (*stack.back() == 0) {
                i = operand;
                continue;
            }
        } else if (op == 0x8000u) {
            break;
        } else {
            return std::nullopt;
        }
        ++i;
    }
    if (stack.empty() || !stack.back()) return std::nullopt;
    return *stack.back() != 0;
}

bool keep_shaders(ShaderSection& section, const std::set<std::uint32_t>& names) {
    for (const auto& device : section.device_data)
        if (device.groups.size() != section.shader_data.size()) return false;
    for (auto& context : section.contexts)
        context.shaders.erase(std::remove_if(context.shaders.begin(), context.shaders.end(),
            [&](const auto& shader) { return !names.count(shader[0]); }), context.shaders.end());
    std::vector<std::size_t> kept;
    for (std::size_t i = 0; i < section.shader_data.size(); ++i)
        if (names.count(section.shader_data[i].name)) kept.push_back(i);
    std::vector<ShaderData> data;
    for (const auto i : kept) data.push_back(std::move(section.shader_data[i]));
    for (auto& device : section.device_data) {
        std::vector<std::vector<ShaderPass>> groups;
        for (const auto i : kept) groups.push_back(std::move(device.groups[i]));
        device.groups = std::move(groups);
    }
    section.shader_data = std::move(data);
    return true;
}

}
