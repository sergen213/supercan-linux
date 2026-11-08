#include "engine/script_vm.hpp"

#include "engine/platform.hpp"
#include "game/numeric.hpp"

#include <capstone/capstone.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <chrono>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace supercan::engine {
namespace {
constexpr std::uint32_t stack_base = 0x1000000, stack_size = 0x100000;
constexpr std::uint32_t native_import_base = 0x80000000;
[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }
std::string hex8(std::uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof text, "%08x", value);
    return text;
}
template <class Container> std::uint32_t read_word(const Container& bytes, std::size_t at) {
    if (at + 4 > bytes.size()) fail("compiled image read outside backing");
    return std::uint32_t(bytes[at]) | std::uint32_t(bytes[at + 1]) << 8 |
           std::uint32_t(bytes[at + 2]) << 16 | std::uint32_t(bytes[at + 3]) << 24;
}
template <class Container> void write_word(Container& bytes, std::size_t at, std::uint32_t value) {
    if (at + 4 > bytes.size()) fail("compiled image write outside backing");
    for (unsigned i = 0; i < 4; ++i) bytes[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
}
} // namespace

struct ScriptVM::StringBinding {
    std::unordered_map<std::uint32_t, StringObject*> by_address;
    std::unordered_map<StringObject*, std::uint32_t> by_object;
    std::unordered_map<std::uint32_t, std::vector<std::uint8_t>> buffers;
    std::uint32_t next_object = 0x2000000, next_buffer = 0x3000000;

    std::uint32_t buffer(std::string_view text) {
        const auto address = next_buffer;
        next_buffer += 0x10000;
        buffers[address].assign(text.begin(), text.end());
        buffers[address].push_back(0);
        return address;
    }
    std::uint32_t add(StringObject* object) {
        if (const auto found = by_object.find(object); found != by_object.end()) return found->second;
        const auto address = next_object;
        next_object += 0x1000;
        by_object[object] = address;
        by_address[address] = object;
        buffer(object->text());
        return address;
    }
    StringObject* object(std::uint32_t address) const {
        const auto found = by_address.find(address);
        return found == by_address.end() ? nullptr : found->second;
    }
    std::uint32_t text_address(StringObject* object) {
        for (const auto& [address, bytes] : buffers)
            if (std::strcmp(reinterpret_cast<const char*>(bytes.data()), object->text()) == 0) return address;
        return buffer(object->text());
    }
};

struct ScriptVM::ObjectBinding {
    enum class Kind { bmap, font, material, view, panel, text, sound, vector, string };
    struct Entry { Kind kind; std::uint32_t base, size; void* pointer; };
    StringBinding strings;
    std::vector<Entry> entries;
    std::unordered_map<void*, std::uint32_t> addresses;
    std::uint32_t next = 0x4000000;

    std::uint32_t add(Kind kind, void* pointer, std::uint32_t size) {
        if (const auto found = addresses.find(pointer); found != addresses.end()) return found->second;
        const auto base = next;
        next += 0x1000;
        addresses[pointer] = base;
        entries.push_back({kind, base, size, pointer});
        if (kind == Kind::string) strings.add(static_cast<StringObject*>(pointer));
        return base;
    }
    Entry* entry(std::uint32_t address) {
        for (auto& entry : entries)
            if (address >= entry.base && address - entry.base < entry.size) return &entry;
        return nullptr;
    }
    template <class T> T* object(Entry& entry) { return static_cast<T*>(entry.pointer); }
    std::uint32_t read(Entry& entry, std::uint32_t address) {
        const auto offset = address - entry.base;
        switch (entry.kind) {
        case Kind::bmap: {
            auto& b = *object<Bmap>(entry);
            switch (offset) {
            case 0x0c: return static_cast<std::uint32_t>(b.width);
            case 0x10: return static_cast<std::uint32_t>(b.height);
            case 0x14: return static_cast<std::uint32_t>(b.bytes_per_pixel);
            case 0x1c: return strings.buffer(std::string_view(reinterpret_cast<const char*>(b.pixels.data()), b.pixels.size()));
            case 0x20: return b.flags;
            case 0x24: return static_cast<std::uint32_t>(b.texture);
            default: return offset < 0x40 && offset >= 0x28 ? std::bit_cast<std::uint32_t>(b.rectangle[(offset - 0x28) / 4]) : 0;
            }
        }
        case Kind::font: {
            auto& f = *object<Font>(entry);
            switch (offset) {
            case 0x0c: return static_cast<std::uint32_t>(f.cell_width);
            case 0x10: return static_cast<std::uint32_t>(f.cell_height);
            case 0x14: return static_cast<std::uint32_t>(f.glyphs);
            case 0x18: return static_cast<std::uint32_t>(f.columns);
            case 0x20: return entry.base + 0x20;
            default: {
                Entry embedded{Kind::bmap, entry.base + 0x20, 0x64, &f.bmap};
                return read(embedded, address);
            }
            }
        }
        case Kind::string: {
            auto& s = *object<StringObject>(entry);
            switch (offset) {
            case 0: return s.id;
            case 4: return s.next ? add(Kind::string, s.next, 0x20) : 0;
            case 8: return strings.buffer(s.name);
            case 0x0c: return strings.text_address(&s);
            case 0x10: return static_cast<std::uint32_t>(s.capacity);
            case 0x14: return s.flags;
            case 0x18: return static_cast<std::uint32_t>(s.line_count);
            case 0x1c: return static_cast<std::uint32_t>(s.cursor);
            default: return 0;
            }
        }
        case Kind::material: return read_word(object<Material>(entry)->data, offset);
        case Kind::view: return read_word(object<ViewObject>(entry)->data, offset);
        case Kind::panel: return read_word(object<PanelObject>(entry)->data, offset);
        case Kind::text: return read_word(object<TextObject>(entry)->data, offset);
        case Kind::sound: return read_word(object<SoundObject>(entry)->data, offset);
        case Kind::vector:
            if (offset < 12) return static_cast<std::uint32_t>(object<VectorObject>(entry)->value[offset / 4]);
            return 0;
        }
        return 0;
    }
    void write(Entry& entry, std::uint32_t address, std::uint32_t value) {
        const auto offset = address - entry.base;
        switch (entry.kind) {
        case Kind::bmap: {
            auto& b = *object<Bmap>(entry);
            switch (offset) {
            case 0x0c: b.width = static_cast<std::int32_t>(value); return;
            case 0x10: b.height = static_cast<std::int32_t>(value); return;
            case 0x14: b.bytes_per_pixel = static_cast<std::int32_t>(value); return;
            case 0x20: b.flags = value; return;
            case 0x24: b.texture = value; return;
            default:
                if (offset >= 0x28 && offset < 0x40) b.rectangle[(offset - 0x28) / 4] = std::bit_cast<float>(value);
                return;
            }
        }
        case Kind::font: {
            auto& f = *object<Font>(entry);
            switch (offset) {
            case 0x0c: f.cell_width = static_cast<std::int32_t>(value); return;
            case 0x10: f.cell_height = static_cast<std::int32_t>(value); return;
            case 0x14: f.glyphs = static_cast<std::int32_t>(value); return;
            case 0x18: f.columns = static_cast<std::int32_t>(value); return;
            default: {
                Entry embedded{Kind::bmap, entry.base + 0x20, 0x64, &f.bmap};
                write(embedded, address, value);
                return;
            }
            }
        }
        case Kind::string: {
            auto& s = *object<StringObject>(entry);
            switch (offset) {
            case 0: s.id = value; return;
            case 0x10: s.capacity = static_cast<std::int32_t>(value); return;
            case 0x14: s.flags = value; return;
            case 0x18: s.line_count = static_cast<std::int32_t>(value); return;
            case 0x1c: s.cursor = static_cast<std::int32_t>(value); return;
            default: return;
            }
        }
        case Kind::material: write_word(object<Material>(entry)->data, offset, value); return;
        case Kind::view: write_word(object<ViewObject>(entry)->data, offset, value); return;
        case Kind::panel: write_word(object<PanelObject>(entry)->data, offset, value); return;
        case Kind::text: write_word(object<TextObject>(entry)->data, offset, value); return;
        case Kind::sound: write_word(object<SoundObject>(entry)->data, offset, value); return;
        case Kind::vector:
            if (offset < 12) object<VectorObject>(entry)->value[offset / 4] = static_cast<GameValue>(value);
            return;
        }
    }
};

struct ScriptVM::ImportBinding {
    std::unordered_map<std::uint32_t, ScriptImport> entries;
};

struct ScriptVM::Frame {
    std::array<std::uint32_t, 8> regs{}; // EAX ECX EDX EBX ESP EBP ESI EDI
    std::array<std::uint8_t, stack_size> stack{};
    std::array<long double, 8> fpu{};
    std::uint32_t eip{}, eflags{2}, function{}, fpu_top{};
    std::vector<std::uint32_t> calls;
    std::vector<std::uint32_t> wait_state;
    bool waiting{};
};

namespace {
std::uint32_t flags_condition(const ScriptVM::Frame& f, x86_insn id) {
    const auto z = (f.eflags & 0x40) != 0, c = (f.eflags & 1) != 0, s = (f.eflags & 0x80) != 0,
               o = (f.eflags & 0x800) != 0, p = (f.eflags & 4) != 0;
    switch (id) {
    case X86_INS_JO: case X86_INS_SETO: case X86_INS_CMOVO: return o;
    case X86_INS_JNO: case X86_INS_SETNO: case X86_INS_CMOVNO: return !o;
    case X86_INS_JB: case X86_INS_SETB: case X86_INS_CMOVB: return c;
    case X86_INS_JAE: case X86_INS_SETAE: case X86_INS_CMOVAE: return !c;
    case X86_INS_JE: case X86_INS_SETE: case X86_INS_CMOVE: return z;
    case X86_INS_JNE: case X86_INS_SETNE: case X86_INS_CMOVNE: return !z;
    case X86_INS_JA: case X86_INS_SETA: case X86_INS_CMOVA: return !c && !z;
    case X86_INS_JBE: case X86_INS_SETBE: case X86_INS_CMOVBE: return c || z;
    case X86_INS_JS: case X86_INS_SETS: case X86_INS_CMOVS: return s;
    case X86_INS_JNS: case X86_INS_SETNS: case X86_INS_CMOVNS: return !s;
    case X86_INS_JP: case X86_INS_SETP: case X86_INS_CMOVP: return p;
    case X86_INS_JNP: case X86_INS_SETNP: case X86_INS_CMOVNP: return !p;
    case X86_INS_JL: case X86_INS_SETL: case X86_INS_CMOVL: return s != o;
    case X86_INS_JGE: case X86_INS_SETGE: case X86_INS_CMOVGE: return s == o;
    case X86_INS_JLE: case X86_INS_SETLE: case X86_INS_CMOVLE: return z || s != o;
    case X86_INS_JG: case X86_INS_SETG: case X86_INS_CMOVG: return !z && s == o;
    default: return 0;
    }
}
std::uint32_t mask(unsigned size) { return size == 1 ? 0xff : size == 2 ? 0xffff : 0xffffffffu; }
std::uint32_t sign_mask(unsigned size) { return size == 1 ? 0x80 : size == 2 ? 0x8000 : 0x80000000u; }
std::int32_t signed_value(std::uint32_t value, unsigned size) {
    if (size == 1) return static_cast<std::int8_t>(value);
    if (size == 2) return static_cast<std::int16_t>(value);
    return static_cast<std::int32_t>(value);
}
void logic_flags(ScriptVM::Frame& f, std::uint32_t result, unsigned size) {
    result &= mask(size);
    f.eflags = (f.eflags & ~0x8c5u) | (result == 0 ? 0x40u : 0) | ((result & sign_mask(size)) ? 0x80u : 0) |
               (std::popcount(result & 0xff) % 2 == 0 ? 4u : 0) | 2u;
}
void add_flags(ScriptVM::Frame& f, std::uint32_t a, std::uint32_t b, std::uint64_t result, unsigned size, bool carry) {
    const auto m = mask(size), sign = sign_mask(size);
    const auto r = static_cast<std::uint32_t>(result) & m;
    const bool cf = size == 32 ? (result >> 32) != 0 : (result >> size) != 0;
    const bool of = (~(a ^ b) & (a ^ r) & sign) != 0;
    f.eflags = (f.eflags & ~0x8c5u) | (cf ? 1u : 0) | (of ? 0x800u : 0);
    if (carry && cf) f.eflags |= 0x10;
    logic_flags(f, r, size);
}
void sub_flags(ScriptVM::Frame& f, std::uint32_t a, std::uint32_t b, std::uint64_t result, unsigned size, bool borrow) {
    const auto m = mask(size), sign = sign_mask(size);
    const auto r = static_cast<std::uint32_t>(result) & m;
    const bool cf = (a & m) < (b & m);
    const bool of = ((a ^ b) & (a ^ r) & sign) != 0;
    f.eflags = (f.eflags & ~0x8c5u) | (cf ? 1u : 0) | (of ? 0x800u : 0);
    if (borrow && cf) f.eflags |= 0x10;
    logic_flags(f, r, size);
}
} // namespace

ScriptVM::ScriptVM(Services services) : services_(std::move(services)), objects_(std::make_unique<ObjectBinding>()),
    strings_(std::make_unique<StringBinding>()), imports_(std::make_unique<ImportBinding>()), frame_(std::make_unique<Frame>()) {
    objects_->strings = *strings_;
}

ScriptVM::~ScriptVM() = default;

void ScriptVM::relocate() {
    auto& image = services_.image;
    if (image.relocated) return;
    const auto data = read_word(image.bytes, 5), code = read_word(image.bytes, 13);
    for (const auto& import : image.imports) {
        const auto target = native_import_base + static_cast<std::uint32_t>(imports_->entries.size());
        imports_->entries[target] = import;
        write_word(image.bytes, import.slot_offset, target);
    }
    for (std::size_t at = read_word(image.bytes, 29);; at += 8) {
        const auto name = read_word(image.bytes, at);
        if (!name) break;
        const auto slot = read_word(image.bytes, at + 4);
        write_word(image.bytes, data + slot, code + read_word(image.bytes, data + slot));
    }
    const auto relocation = read_word(image.bytes, 53), count = read_word(image.bytes, 57) / 4;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto slot = read_word(image.bytes, relocation + i * 4);
        if (slot < read_word(image.bytes, 9)) write_word(image.bytes, data + slot, read_word(image.bytes, data + slot) + data);
    }
    image.relocated = true;
}

void ScriptVM::start_main() {
    relocate();
    auto& f = *frame_;
    // Metadata object handles and engine variable pointers.
    for (const auto& item : services_.state.metadata_objects) {
        const auto address = read_word(services_.image.bytes, read_word(services_.image.bytes, 5) + item.data_relative_slot);
        void* pointer = item.object;
        ObjectBinding::Kind kind = ObjectBinding::Kind::vector;
        std::uint32_t size = 0;
        if (item.type == "BMAP") { kind = ObjectBinding::Kind::bmap; size = 0x64; }
        else if (item.type == "FONT") { kind = ObjectBinding::Kind::font; size = 0xc4; }
        else if (item.type == "MATERIAL") { kind = ObjectBinding::Kind::material; size = 0x2c4; }
        else if (item.type == "VIEW") { kind = ObjectBinding::Kind::view; size = 0xf8; }
        else if (item.type == "PANEL") { kind = ObjectBinding::Kind::panel; size = 0x64; }
        else if (item.type == "TEXT") { kind = ObjectBinding::Kind::text; size = 0x64; }
        else if (item.type == "SOUND") { kind = ObjectBinding::Kind::sound; size = 0x18; }
        else if (item.type == "STRING") { kind = ObjectBinding::Kind::string; size = 0x20; }
        const auto handle = objects_->add(kind, pointer, size);
        write_word(services_.image.bytes, read_word(services_.image.bytes, 5) + item.data_relative_slot, handle);
        (void)address;
    }
    for (auto* node = services_.state.string_list.head; node; node = node->next) objects_->add(ObjectBinding::Kind::string, node, 0x20);
    if (services_.state.camera) objects_->add(ObjectBinding::Kind::view, services_.state.camera, 0xf8);
    for (const auto& [name, material] : services_.state.materials) objects_->add(ObjectBinding::Kind::material, material, 0x2c4);
    const auto bind_object = [&](std::string_view name, void* pointer, ObjectBinding::Kind kind, std::uint32_t size) {
        const auto handle = objects_->add(kind, pointer, size);
        for (const auto& variable : services_.state.compiled_variables)
            if (ascii_stricmp(variable.name, name) == 0) write_word(services_.image.bytes, read_word(services_.image.bytes, 5) + variable.data_relative_slot, handle);
    };
    bind_object("camera", services_.state.camera, ObjectBinding::Kind::view, 0xf8);
    for (const auto& [name, object] : services_.state.metadata_by_name) {
        const auto handle = objects_->addresses.at(object);
        for (const auto& variable : services_.state.compiled_variables)
            if (ascii_stricmp(variable.name, name) == 0) write_word(services_.image.bytes, read_word(services_.image.bytes, 5) + variable.data_relative_slot, handle);
    }
    for (const auto& [name, object] : services_.state.named_strings) {
        const auto handle = objects_->add(ObjectBinding::Kind::string, object, 0x20);
        for (const auto& variable : services_.state.compiled_variables)
            if (ascii_stricmp(variable.name, name) == 0) write_word(services_.image.bytes, read_word(services_.image.bytes, 5) + variable.data_relative_slot, handle);
    }
    for (const auto& variable : services_.state.compiled_variables) {
        if (services_.state.vars.contains(variable.name)) {
            auto& cell = services_.state.vars[variable.name];
            (void)cell; // read/write uses compiled slot through native_variable below.
        }
    }
    f.regs.fill(0);
    f.regs[4] = stack_base + stack_size - 4;
    f.eip = services_.image.main_offset;
    f.function = services_.image.main_offset;
    f.calls.clear();
    f.waiting = false;
    running_ = true;
    run();
    for (const auto index : services_.registry.startups()) {
        f.regs.fill(0); f.regs[4] = stack_base + stack_size - 4;
        f.eip = f.function = services_.registry.at(index).code_offset;
        f.calls.clear();
        running_ = true;
        run();
    }
}
std::int32_t ScriptVM::invoke(std::uint32_t code_offset) {
    relocate();
    auto& f = *frame_;
    f.regs.fill(0);
    f.regs[4] = stack_base + stack_size - 4;
    f.eip = f.function = code_offset;
    f.calls.clear();
    f.waiting = false;
    running_ = true;
    run();
    return static_cast<std::int32_t>(f.regs[0]);
}


namespace {
struct NativeMemory {
    ScriptVM& vm;
    ScriptVM::Frame& f;
    ScriptVM::ObjectBinding& objects;
    std::unordered_map<std::uint32_t, GameValue*> variables;

    std::uint32_t read(std::uint32_t address, unsigned size) {
        if (const auto found = variables.find(address); found != variables.end()) {
            const auto value = static_cast<std::uint32_t>(*found->second);
            return size == 4 ? value : value & mask(size);
        }
        if (address < vm.services_.image.bytes.size()) {
            std::uint32_t result = 0;
            for (unsigned i = 0; i < size; ++i) result |= std::uint32_t(vm.services_.image.bytes[address + i]) << (8 * i);
            return result;
        }
        if (address >= stack_base && address - stack_base + size <= stack_size) {
            std::uint32_t result = 0;
            for (unsigned i = 0; i < size; ++i) result |= std::uint32_t(f.stack[address - stack_base + i]) << (8 * i);
            return result;
        }
        if (auto* entry = objects.entry(address)) return objects.read(*entry, address) & mask(size);
        if (const auto base = address & ~0xfffu; auto* object = objects.strings.object(base)) {
            ScriptVM::ObjectBinding::Entry embedded{ScriptVM::ObjectBinding::Kind::string, base, 0x20, object};
            return objects.read(embedded, address) & mask(size);
        }
        for (const auto& [base, bytes] : objects.strings.buffers) {
            if (address >= base && address - base < bytes.size()) {
                std::uint32_t result = 0;
                for (unsigned i = 0; i < size && address + i - base < bytes.size(); ++i) result |= std::uint32_t(bytes[address + i - base]) << (8 * i);
                return result;
            }
        }
        fail("compiled read outside mapped memory at " + hex8(address) + " executing " + hex8(f.eip));
    }
    void write(std::uint32_t address, std::uint32_t value, unsigned size) {
        if (const auto found = variables.find(address); found != variables.end()) {
            if (size == 4) *found->second = static_cast<GameValue>(value);
            else if (size == 1) *found->second = static_cast<GameValue>((static_cast<std::uint32_t>(*found->second) & ~0xffu) | (value & 0xff));
            else if (size == 2) *found->second = static_cast<GameValue>((static_cast<std::uint32_t>(*found->second) & ~0xffffu) | (value & 0xffff));
            return;
        }
        if (address < vm.services_.image.bytes.size()) {
            for (unsigned i = 0; i < size; ++i) vm.services_.image.bytes[address + i] = static_cast<std::uint8_t>(value >> (8 * i));
            return;
        }
        if (address >= stack_base && address - stack_base + size <= stack_size) {
            for (unsigned i = 0; i < size; ++i) f.stack[address - stack_base + i] = static_cast<std::uint8_t>(value >> (8 * i));
            return;
        }
        if (auto* entry = objects.entry(address)) { objects.write(*entry, address, value); return; }
        if (const auto base = address & ~0xfffu; auto* object = objects.strings.object(base)) {
            ScriptVM::ObjectBinding::Entry embedded{ScriptVM::ObjectBinding::Kind::string, base, 0x20, object};
            objects.write(embedded, address, value);
            return;
        }
        for (auto& [base, bytes] : objects.strings.buffers) {
            if (address >= base && address - base < bytes.size()) {
                for (unsigned i = 0; i < size && address + i - base < bytes.size(); ++i) bytes[address + i - base] = static_cast<std::uint8_t>(value >> (8 * i));
                return;
            }
        }
        fail("compiled write outside mapped memory at " + hex8(address) + " executing " + hex8(f.eip));
    }
    std::string text(std::uint32_t address) {
        if (auto* object = objects.strings.object(address)) return object->text();
        std::string out;
        for (unsigned i = 0; i < 0x100000; ++i) {
            const auto c = read(address + i, 1);
            if (!c) break;
            out.push_back(static_cast<char>(c));
        }
        return out;
    }
};
} // namespace

void ScriptVM::run() {
    auto& f = *frame_;
    NativeMemory memory{*this, f, *objects_, {}};
    for (const auto& variable : services_.state.compiled_variables) {
        const auto address = read_word(services_.image.bytes, 5) + variable.data_relative_slot;
        const bool imported = std::any_of(services_.image.imports.begin(), services_.image.imports.end(),
                                         [&](const ScriptImport& import) { return import.slot_offset == address; });
        if (!imported && services_.state.vars.contains(variable.name)) memory.variables[address] = services_.state.vars[variable.name].value.data();
    }
    csh handle = 0;
    if (cs_open(CS_ARCH_X86, CS_MODE_32, &handle) != CS_ERR_OK) fail("capstone x86 initialization failed");
    if (cs_option(handle, CS_OPT_DETAIL, CS_OPT_ON) != CS_ERR_OK) { cs_close(&handle); fail("capstone detail initialization failed"); }
    cs_insn* insn = cs_malloc(handle);
    if (!insn) { cs_close(&handle); throw std::bad_alloc(); }
    const auto register_index = [](x86_reg reg) -> int {
        switch (reg) {
        case X86_REG_EAX: return 0; case X86_REG_ECX: return 1; case X86_REG_EDX: return 2; case X86_REG_EBX: return 3;
        case X86_REG_ESP: return 4; case X86_REG_EBP: return 5; case X86_REG_ESI: return 6; case X86_REG_EDI: return 7;
        default: return -1;
        }
    };
    const auto operand_size = [](const cs_x86_op& op) { return op.size ? op.size : 4; };
    const auto read_register = [&](x86_reg r, unsigned size) -> std::uint32_t {
        const int index = register_index(r);
        if (index >= 0) return f.regs[index] & mask(size);
        switch (r) {
        case X86_REG_AL: return f.regs[0] & 0xff; case X86_REG_AH: return (f.regs[0] >> 8) & 0xff;
        case X86_REG_BL: return f.regs[3] & 0xff; case X86_REG_BH: return (f.regs[3] >> 8) & 0xff;
        case X86_REG_CL: return f.regs[1] & 0xff; case X86_REG_CH: return (f.regs[1] >> 8) & 0xff;
        case X86_REG_DL: return f.regs[2] & 0xff; case X86_REG_DH: return (f.regs[2] >> 8) & 0xff;
        default: fail("unsupported x86 register");
        }
    };
    const auto write_register = [&](x86_reg r, std::uint32_t value, unsigned size) {
        const int index = register_index(r);
        if (index >= 0) {
            if (size == 4) f.regs[index] = value;
            else f.regs[index] = (f.regs[index] & ~mask(size)) | (value & mask(size));
            return;
        }
        switch (r) {
        case X86_REG_AL: f.regs[0] = (f.regs[0] & ~0xffu) | (value & 0xff); return;
        case X86_REG_AH: f.regs[0] = (f.regs[0] & ~0xff00u) | ((value & 0xff) << 8); return;
        case X86_REG_BL: f.regs[3] = (f.regs[3] & ~0xffu) | (value & 0xff); return;
        case X86_REG_BH: f.regs[3] = (f.regs[3] & ~0xff00u) | ((value & 0xff) << 8); return;
        case X86_REG_CL: f.regs[1] = (f.regs[1] & ~0xffu) | (value & 0xff); return;
        case X86_REG_CH: f.regs[1] = (f.regs[1] & ~0xff00u) | ((value & 0xff) << 8); return;
        case X86_REG_DL: f.regs[2] = (f.regs[2] & ~0xffu) | (value & 0xff); return;
        case X86_REG_DH: f.regs[2] = (f.regs[2] & ~0xff00u) | ((value & 0xff) << 8); return;
        default: fail("unsupported x86 register write");
        }
    };
    const auto address_of = [&](const cs_x86_op& op) -> std::uint32_t {
        std::uint32_t address = static_cast<std::uint32_t>(op.mem.disp);
        if (op.mem.base != X86_REG_INVALID) address += read_register(op.mem.base, 4);
        if (op.mem.index != X86_REG_INVALID) address += read_register(op.mem.index, 4) * op.mem.scale;
        return address;
    };
    const auto read_operand = [&](const cs_x86_op& op) -> std::uint32_t {
        switch (op.type) {
        case X86_OP_REG: return read_register(op.reg, operand_size(op));
        case X86_OP_IMM: return static_cast<std::uint32_t>(op.imm) & mask(operand_size(op));
        case X86_OP_MEM: return memory.read(address_of(op), operand_size(op));
        default: fail("unsupported x86 operand");
        }
    };
    const auto write_operand = [&](const cs_x86_op& op, std::uint32_t value) {
        switch (op.type) {
        case X86_OP_REG: write_register(op.reg, value, operand_size(op)); return;
        case X86_OP_MEM: memory.write(address_of(op), value, operand_size(op)); return;
        default: fail("unsupported x86 destination");
        }
    };
    const auto push = [&](std::uint32_t value) { f.regs[4] -= 4; memory.write(f.regs[4], value, 4); };
    const auto pop = [&] { const auto value = memory.read(f.regs[4], 4); f.regs[4] += 4; return value; };
    const auto fpop = [&] { const auto value = f.fpu[f.fpu_top]; f.fpu_top = (f.fpu_top + 1) & 7; return value; };
    const auto fpush = [&](long double value) { f.fpu_top = (f.fpu_top + 7) & 7; f.fpu[f.fpu_top] = value; };
    std::size_t steps = 0;
    std::uint32_t previous_eip = ~0u;
    while (running_ && !f.waiting) {
        if (++steps > 1000000) fail("compiled instruction limit reached at " + hex8(f.eip));
        if (f.eip == 0) fail("compiled null EIP after " + hex8(previous_eip));
        previous_eip = f.eip;
        if (f.eip >= services_.image.bytes.size()) fail("compiled EIP outside image: " + hex8(f.eip));
        const auto* code = services_.image.bytes.data() + f.eip;
        auto remaining = services_.image.bytes.size() - f.eip;
        std::uint64_t instruction_address = f.eip;
        if (!cs_disasm_iter(handle, &code, &remaining, &instruction_address, insn)) fail("unsupported x86 instruction at " + hex8(f.eip));
        f.eip = static_cast<std::uint32_t>(instruction_address);
        const auto& x = insn->detail->x86;
        const auto& ops = x.operands;
        const auto id = insn->id;
        if (id == X86_INS_NOP || id == X86_INS_WAIT || id == X86_INS_FNOP) continue;
        if (id == X86_INS_MOV) { write_operand(ops[0], read_operand(ops[1])); continue; }
        if (id == X86_INS_MOVZX || id == X86_INS_MOVSX) {
            auto value = read_operand(ops[1]);
            if (id == X86_INS_MOVSX) value = static_cast<std::uint32_t>(signed_value(value, operand_size(ops[1])));
            write_operand(ops[0], value);
            continue;
        }
        if (id == X86_INS_LEA) { write_operand(ops[0], address_of(ops[1])); continue; }
        if (id == X86_INS_XCHG) {
            const auto a = read_operand(ops[0]), b = read_operand(ops[1]);
            write_operand(ops[0], b); write_operand(ops[1], a);
            continue;
        }
        if (id == X86_INS_PUSH) { push(read_operand(ops[0])); continue; }
        if (id == X86_INS_POP) { write_operand(ops[0], pop()); continue; }
        if (id == X86_INS_PUSHFD) { push(f.eflags); continue; }
        if (id == X86_INS_POPFD) { f.eflags = pop() | 2u; continue; }
        if (id == X86_INS_PUSHAL || id == X86_INS_POPAL) {
            if (id == X86_INS_PUSHAL) for (int i = 0; i < 8; ++i) push(f.regs[i]);
            else for (int i = 7; i >= 0; --i) f.regs[i] = pop();
            continue;
        }
        if (id == X86_INS_CALL) {
            const auto target = read_operand(ops[0]);
            push(f.eip);
            f.calls.push_back(f.function);
            f.eip = target;
            if (target >= native_import_base) { f.eip = pop(); f.calls.pop_back(); invoke_import(target); }
            continue;
        }
        if (id == X86_INS_RET || id == X86_INS_RETF) {
            f.eip = pop();
            if (f.eip == 0) { running_ = false; f.calls.clear(); continue; }
            if (id == X86_INS_RET && ops[0].type == X86_OP_IMM) f.regs[4] += static_cast<std::uint32_t>(ops[0].imm);
            if (f.calls.empty()) running_ = false;
            else { f.function = f.calls.back(); f.calls.pop_back(); }
            continue;
        }
        if (id == X86_INS_JMP) { f.eip = read_operand(ops[0]); continue; }
        if (id == X86_INS_JCXZ || id == X86_INS_JECXZ) {
            if ((id == X86_INS_JCXZ ? (f.regs[1] & 0xffff) == 0 : f.regs[1] == 0)) f.eip = read_operand(ops[0]);
            continue;
        }
        if (id == X86_INS_JO || id == X86_INS_JNO || id == X86_INS_JB || id == X86_INS_JAE || id == X86_INS_JE ||
            id == X86_INS_JNE || id == X86_INS_JA || id == X86_INS_JBE || id == X86_INS_JS || id == X86_INS_JNS ||
            id == X86_INS_JP || id == X86_INS_JNP || id == X86_INS_JL || id == X86_INS_JGE || id == X86_INS_JLE || id == X86_INS_JG) {
            if (flags_condition(f, static_cast<x86_insn>(id))) f.eip = read_operand(ops[0]);
            continue;
        }
        if (id == X86_INS_CMOVO || id == X86_INS_CMOVNO || id == X86_INS_CMOVB || id == X86_INS_CMOVAE ||
            id == X86_INS_CMOVE || id == X86_INS_CMOVNE || id == X86_INS_CMOVA || id == X86_INS_CMOVBE ||
            id == X86_INS_CMOVS || id == X86_INS_CMOVNS || id == X86_INS_CMOVP || id == X86_INS_CMOVNP ||
            id == X86_INS_CMOVL || id == X86_INS_CMOVGE || id == X86_INS_CMOVLE || id == X86_INS_CMOVG) {
            if (flags_condition(f, static_cast<x86_insn>(id))) write_operand(ops[0], read_operand(ops[1]));
            continue;
        }
        if (id == X86_INS_SETO || id == X86_INS_SETNO || id == X86_INS_SETB || id == X86_INS_SETAE || id == X86_INS_SETE ||
            id == X86_INS_SETNE || id == X86_INS_SETA || id == X86_INS_SETBE || id == X86_INS_SETS || id == X86_INS_SETNS ||
            id == X86_INS_SETP || id == X86_INS_SETNP || id == X86_INS_SETL || id == X86_INS_SETGE || id == X86_INS_SETLE || id == X86_INS_SETG) {
            write_operand(ops[0], flags_condition(f, static_cast<x86_insn>(id)));
            continue;
        }
        if (id == X86_INS_ADD || id == X86_INS_SUB || id == X86_INS_CMP || id == X86_INS_ADC || id == X86_INS_SBB) {
            const auto a = read_operand(ops[0]), b = read_operand(ops[1]);
            const auto size = operand_size(ops[0]);
            const auto carry = (id == X86_INS_ADC || id == X86_INS_SBB) ? f.eflags & 1 : 0;
            const auto result = id == X86_INS_ADD || id == X86_INS_ADC ? std::uint64_t(a) + b + carry : std::uint64_t(a) - b - carry;
            if (id == X86_INS_ADD || id == X86_INS_ADC) add_flags(f, a, b + carry, result, size, true);
            else sub_flags(f, a, b + carry, result, size, true);
            if (id != X86_INS_CMP) write_operand(ops[0], static_cast<std::uint32_t>(result));
            continue;
        }
        if (id == X86_INS_INC || id == X86_INS_DEC) {
            const auto a = read_operand(ops[0]);
            const auto result = id == X86_INS_INC ? std::uint64_t(a) + 1 : std::uint64_t(a) - 1;
            const auto flags = f.eflags;
            if (id == X86_INS_INC) add_flags(f, a, 1, result, operand_size(ops[0]), false);
            else sub_flags(f, a, 1, result, operand_size(ops[0]), false);
            f.eflags = (f.eflags & ~1u) | (flags & 1u);
            write_operand(ops[0], static_cast<std::uint32_t>(result));
            continue;
        }
        if (id == X86_INS_NEG) {
            const auto a = read_operand(ops[0]);
            sub_flags(f, 0, a, std::uint64_t(0) - a, operand_size(ops[0]), true);
            write_operand(ops[0], 0u - a);
            continue;
        }
        if (id == X86_INS_NOT) { write_operand(ops[0], ~read_operand(ops[0])); continue; }
        if (id == X86_INS_AND || id == X86_INS_OR || id == X86_INS_XOR || id == X86_INS_TEST) {
            const auto result = id == X86_INS_AND || id == X86_INS_TEST ? read_operand(ops[0]) & read_operand(ops[1]) :
                                  id == X86_INS_OR ? read_operand(ops[0]) | read_operand(ops[1]) : read_operand(ops[0]) ^ read_operand(ops[1]);
            logic_flags(f, result, operand_size(ops[0]));
            if (id != X86_INS_TEST) write_operand(ops[0], result);
            continue;
        }
        if (id == X86_INS_SHL || id == X86_INS_SAL || id == X86_INS_SHR || id == X86_INS_SAR) {
            const auto size = operand_size(ops[0]);
            const auto a = read_operand(ops[0]);
            const auto count = read_operand(ops[1]) & 31;
            if (!count) continue;
            std::uint32_t result = 0;
            if (id == X86_INS_SHR) result = (a & mask(size)) >> count;
            else if (id == X86_INS_SAR) result = static_cast<std::uint32_t>(signed_value(a, size) >> count);
            else result = a << count;
            const auto old = f.eflags;
            logic_flags(f, result, size);
            f.eflags = (f.eflags & ~1u) | (old & 1u);
            write_operand(ops[0], result);
            continue;
        }
        if (id == X86_INS_SHLD || id == X86_INS_SHRD) {
            const auto size = operand_size(ops[0]);
            const auto a = read_operand(ops[0]), b = read_operand(ops[1]);
            const auto count = read_operand(ops[2]) & 31;
            if (!count) continue;
            const auto wide = (std::uint64_t(a) << 32) | b;
            const auto result = id == X86_INS_SHLD ? static_cast<std::uint32_t>(wide >> (64 - count)) : static_cast<std::uint32_t>(wide >> count);
            write_operand(ops[0], result & mask(size));
            continue;
        }
        if (id == X86_INS_IMUL || id == X86_INS_MUL) {
            const auto size = operand_size(ops[x.op_count - 1]);
            if (x.op_count == 1) {
                const auto a = read_operand(ops[0]);
                if (size == 1) {
                    const auto result = id == X86_INS_IMUL ? std::uint64_t(static_cast<std::int16_t>(static_cast<std::int8_t>(a)) * static_cast<std::int8_t>(read_register(X86_REG_AL, 1))) : std::uint64_t(a) * read_register(X86_REG_AL, 1);
                    write_register(X86_REG_AX, static_cast<std::uint32_t>(result), 2);
                } else if (size == 2) {
                    const auto result = id == X86_INS_IMUL ? std::uint64_t(static_cast<std::int32_t>(static_cast<std::int16_t>(a)) * static_cast<std::int16_t>(read_register(X86_REG_AX, 2))) : std::uint64_t(a) * read_register(X86_REG_AX, 2);
                    write_register(X86_REG_AX, static_cast<std::uint32_t>(result), 2);
                    write_register(X86_REG_DX, static_cast<std::uint32_t>(result >> 16), 2);
                } else {
                    const auto result = id == X86_INS_IMUL ? std::uint64_t(static_cast<std::int64_t>(static_cast<std::int32_t>(a)) * static_cast<std::int32_t>(f.regs[0])) : std::uint64_t(a) * f.regs[0];
                    f.regs[0] = static_cast<std::uint32_t>(result);
                    f.regs[2] = static_cast<std::uint32_t>(result >> 32);
                }
            } else if (x.op_count == 2) {
                const auto result = static_cast<std::uint64_t>(static_cast<std::int64_t>(signed_value(read_operand(ops[0]), size)) * signed_value(read_operand(ops[1]), size));
                write_operand(ops[0], static_cast<std::uint32_t>(result));
            } else {
                const auto result = static_cast<std::uint64_t>(static_cast<std::int64_t>(signed_value(read_operand(ops[1]), size)) * signed_value(read_operand(ops[2]), size));
                write_operand(ops[0], static_cast<std::uint32_t>(result));
            }
            continue;
        }
        if (id == X86_INS_IDIV || id == X86_INS_DIV) {
            const auto size = operand_size(ops[0]);
            const auto divisor = read_operand(ops[0]);
            if (!divisor) throw std::runtime_error("compiled division by zero");
            if (size == 4) {
                const auto dividend = (std::uint64_t(f.regs[2]) << 32) | f.regs[0];
                if (id == X86_INS_IDIV) {
                    const auto q = static_cast<std::int64_t>(dividend) / static_cast<std::int32_t>(divisor);
                    const auto r = static_cast<std::int64_t>(dividend) % static_cast<std::int32_t>(divisor);
                    f.regs[0] = static_cast<std::uint32_t>(q); f.regs[2] = static_cast<std::uint32_t>(r);
                } else { f.regs[0] = static_cast<std::uint32_t>(dividend / divisor); f.regs[2] = static_cast<std::uint32_t>(dividend % divisor); }
            } else if (size == 2) {
                const auto dividend = (std::uint32_t(f.regs[2] & 0xffff) << 16) | (f.regs[0] & 0xffff);
                if (id == X86_INS_IDIV) {
                    const auto q = static_cast<std::int32_t>(dividend) / static_cast<std::int16_t>(divisor);
                    const auto r = static_cast<std::int32_t>(dividend) % static_cast<std::int16_t>(divisor);
                    write_register(X86_REG_AX, static_cast<std::uint32_t>(q), 2); write_register(X86_REG_DX, static_cast<std::uint32_t>(r), 2);
                } else { write_register(X86_REG_AX, dividend / divisor, 2); write_register(X86_REG_DX, dividend % divisor, 2); }
            } else {
                const auto dividend = f.regs[0] & 0xffff;
                const auto q = dividend / divisor, r = dividend % divisor;
                write_register(X86_REG_AL, q, 1); write_register(X86_REG_AH, r, 1);
            }
            continue;
        }
        if (id == X86_INS_CDQ) { f.regs[2] = (f.regs[0] & 0x80000000u) ? 0xffffffffu : 0; continue; }
        if (id == X86_INS_CWDE) { write_register(X86_REG_EAX, static_cast<std::uint32_t>(static_cast<std::int16_t>(f.regs[0])), 4); continue; }
        if (id == X86_INS_CBW) { write_register(X86_REG_AX, static_cast<std::uint32_t>(static_cast<std::int8_t>(f.regs[0])), 2); continue; }
        if (id == X86_INS_BSWAP) { const auto a = read_operand(ops[0]); write_operand(ops[0], ((a & 0xff) << 24) | ((a & 0xff00) << 8) | ((a >> 8) & 0xff00) | ((a >> 24) & 0xff)); continue; }
        if (id == X86_INS_BT || id == X86_INS_BTS || id == X86_INS_BTR || id == X86_INS_BTC) {
            const auto base = read_operand(ops[0]), bit = read_operand(ops[1]) & 31;
            if (base & (1u << bit)) f.eflags |= 1; else f.eflags &= ~1u;
            if (id == X86_INS_BTS) write_operand(ops[0], base | (1u << bit));
            else if (id == X86_INS_BTR) write_operand(ops[0], base & ~(1u << bit));
            else if (id == X86_INS_BTC) write_operand(ops[0], base ^ (1u << bit));
            continue;
        }
        if (id == X86_INS_BSF || id == X86_INS_BSR) {
            const auto value = read_operand(ops[1]);
            if (!value) { f.eflags |= 0x40; continue; }
            f.eflags &= ~0x40u;
            write_operand(ops[0], id == X86_INS_BSF ? std::countr_zero(value) : 31 - std::countl_zero(value));
            continue;
        }
        if (id == X86_INS_MOVSB || id == X86_INS_MOVSW || id == X86_INS_MOVSD ||
            id == X86_INS_STOSB || id == X86_INS_STOSW || id == X86_INS_STOSD) {
            const auto size = id == X86_INS_MOVSB || id == X86_INS_STOSB ? 1 : id == X86_INS_MOVSW || id == X86_INS_STOSW ? 2 : 4;
            auto count = (x.prefix[0] == X86_PREFIX_REP || x.prefix[0] == X86_PREFIX_REPE) ? f.regs[1] : 1;
            while (count--) {
                if (id == X86_INS_STOSB || id == X86_INS_STOSW || id == X86_INS_STOSD) {
                    memory.write(f.regs[7], f.regs[0], size);
                } else memory.write(f.regs[7], memory.read(f.regs[6], size), size);
                f.regs[6] += size; f.regs[7] += size;
            }
            continue;
        }
        if (id == X86_INS_CMPSB || id == X86_INS_CMPSW || id == X86_INS_CMPSD || id == X86_INS_SCASB || id == X86_INS_SCASW || id == X86_INS_SCASD) {
            const auto size = id == X86_INS_CMPSB || id == X86_INS_SCASB ? 1 : id == X86_INS_CMPSW || id == X86_INS_SCASW ? 2 : 4;
            auto count = (x.prefix[0] == X86_PREFIX_REP || x.prefix[0] == X86_PREFIX_REPE || x.prefix[0] == X86_PREFIX_REPNE) ? f.regs[1] : 1;
            while (count--) {
                const auto a = id == X86_INS_SCASB || id == X86_INS_SCASW || id == X86_INS_SCASD ? f.regs[0] : memory.read(f.regs[6], size);
                const auto b = memory.read(f.regs[7], size);
                sub_flags(f, a, b, std::uint64_t(a) - b, size, true);
                f.regs[6] += size; f.regs[7] += size;
                if ((x.prefix[0] == X86_PREFIX_REPE && !(f.eflags & 0x40)) || (x.prefix[0] == X86_PREFIX_REPNE && (f.eflags & 0x40))) break;
            }
            continue;
        }
        if (id == X86_INS_FLD) {
            if (ops[0].type == X86_OP_MEM) {
                const auto address = address_of(ops[0]);
                if (ops[0].size == 4) fpush(static_cast<long double>(std::bit_cast<float>(memory.read(address, 4))));
                else if (ops[0].size == 8) fpush(static_cast<long double>(std::bit_cast<double>(static_cast<std::uint64_t>(memory.read(address, 4)) | (std::uint64_t(memory.read(address + 4, 4)) << 32))));
                else fpush(static_cast<long double>(memory.read(address, 4)));
            } else fpush(f.fpu[(f.fpu_top + static_cast<unsigned>(ops[0].imm)) & 7]);
            continue;
        }
        if (id == X86_INS_FILD) {
            const auto value = static_cast<std::int32_t>(read_operand(ops[0]));
            fpush(static_cast<long double>(value));
            continue;
        }
        if (id == X86_INS_FLD1) { fpush(1.0L); continue; }
        if (id == X86_INS_FLDZ) { fpush(0.0L); continue; }
        if (id == X86_INS_FST || id == X86_INS_FSTP) {
            const auto value = f.fpu[f.fpu_top];
            if (ops[0].type == X86_OP_MEM) {
                const auto address = address_of(ops[0]);
                if (ops[0].size == 4) memory.write(address, std::bit_cast<std::uint32_t>(static_cast<float>(value)), 4);
                else if (ops[0].size == 8) {
                    const auto bits = std::bit_cast<std::uint64_t>(static_cast<double>(value));
                    memory.write(address, static_cast<std::uint32_t>(bits), 4); memory.write(address + 4, static_cast<std::uint32_t>(bits >> 32), 4);
                } else memory.write(address, static_cast<std::uint32_t>(value), 4);
            } else f.fpu[(f.fpu_top + static_cast<unsigned>(ops[0].imm)) & 7] = value;
            if (id == X86_INS_FSTP) static_cast<void>(fpop());
            continue;
        }
        if (id == X86_INS_FIST || id == X86_INS_FISTP || id == X86_INS_FISTTP) {
            const auto value = id == X86_INS_FISTTP ? static_cast<std::int64_t>(f.fpu[f.fpu_top]) : std::lrint(f.fpu[f.fpu_top]);
            memory.write(address_of(ops[0]), static_cast<std::uint32_t>(value), operand_size(ops[0]));
            if (id != X86_INS_FIST) static_cast<void>(fpop());
            continue;
        }
        if (id == X86_INS_FMUL || id == X86_INS_FMULP || id == X86_INS_FADD || std::strcmp(insn->mnemonic, "faddp") == 0 ||
            id == X86_INS_FSUB || id == X86_INS_FSUBP || id == X86_INS_FSUBR || id == X86_INS_FSUBRP ||
            id == X86_INS_FDIV || id == X86_INS_FDIVP || id == X86_INS_FDIVR || id == X86_INS_FDIVRP) {
            const auto rhs = ops[0].type == X86_OP_MEM ? static_cast<long double>(std::bit_cast<float>(read_operand(ops[0]))) : f.fpu[(f.fpu_top + static_cast<unsigned>(ops[0].imm)) & 7];
            const auto lhs = f.fpu[f.fpu_top];
            long double result = lhs;
            if (id == X86_INS_FMUL || id == X86_INS_FMULP) result = lhs * rhs;
            else if (id == X86_INS_FADD || std::strcmp(insn->mnemonic, "faddp") == 0) result = lhs + rhs;
            else if (id == X86_INS_FSUB || id == X86_INS_FSUBP) result = lhs - rhs;
            else if (id == X86_INS_FSUBR || id == X86_INS_FSUBRP) result = rhs - lhs;
            else if (id == X86_INS_FDIV || id == X86_INS_FDIVP) result = lhs / rhs;
            else result = rhs / lhs;
            if (x.op_count > 1 && ops[0].type == X86_OP_REG) f.fpu[(f.fpu_top + static_cast<unsigned>(ops[0].imm)) & 7] = result;
            else f.fpu[f.fpu_top] = result;
            if (id == X86_INS_FMULP || std::strcmp(insn->mnemonic, "faddp") == 0 || id == X86_INS_FSUBP || id == X86_INS_FSUBRP || id == X86_INS_FDIVP || id == X86_INS_FDIVRP) static_cast<void>(fpop());
            continue;
        }
        if (id == X86_INS_FXCH) { std::swap(f.fpu[f.fpu_top], f.fpu[(f.fpu_top + static_cast<unsigned>(ops[0].imm)) & 7]); continue; }
        if (id == X86_INS_FCHS) { f.fpu[f.fpu_top] = -f.fpu[f.fpu_top]; continue; }
        if (id == X86_INS_FABS) { f.fpu[f.fpu_top] = std::fabs(f.fpu[f.fpu_top]); continue; }
        if (id == X86_INS_FSQRT) { f.fpu[f.fpu_top] = std::sqrt(f.fpu[f.fpu_top]); continue; }
        if (id == X86_INS_FSIN) { f.fpu[f.fpu_top] = std::sin(f.fpu[f.fpu_top]); continue; }
        if (id == X86_INS_FCOS) { f.fpu[f.fpu_top] = std::cos(f.fpu[f.fpu_top]); continue; }
        if (id == X86_INS_FRNDINT) { f.fpu[f.fpu_top] = std::nearbyint(f.fpu[f.fpu_top]); continue; }
        if (id == X86_INS_FPREM || id == X86_INS_FPREM1) { f.fpu[f.fpu_top] = std::fmod(f.fpu[f.fpu_top], f.fpu[(f.fpu_top + 1) & 7]); continue; }
        if (id == X86_INS_FSCALE) { f.fpu[f.fpu_top] = std::scalbn(f.fpu[f.fpu_top], static_cast<int>(f.fpu[(f.fpu_top + 1) & 7])); continue; }
        if (id == X86_INS_FCOM || id == X86_INS_FCOMP || id == X86_INS_FCOMPP || id == X86_INS_FTST || id == X86_INS_FUCOM || id == X86_INS_FUCOMP || id == X86_INS_FUCOMPP) {
            const auto lhs = f.fpu[f.fpu_top], rhs = ops[0].type == X86_OP_MEM ? static_cast<long double>(std::bit_cast<float>(read_operand(ops[0]))) : f.fpu[(f.fpu_top + static_cast<unsigned>(ops[0].imm)) & 7];
            f.eflags &= ~0x4500u;
            if (std::isnan(lhs) || std::isnan(rhs)) f.eflags |= 0x4500;
            else if (lhs > rhs) f.eflags |= 0x100;
            else if (lhs < rhs) f.eflags |= 0x400;
            else f.eflags |= 0x4000;
            if (id == X86_INS_FCOMP || id == X86_INS_FUCOMP) static_cast<void>(fpop());
            if (id == X86_INS_FCOMPP || id == X86_INS_FUCOMPP) { static_cast<void>(fpop()); static_cast<void>(fpop()); }
            continue;
        }
        if (id == X86_INS_FCOMI || std::strcmp(insn->mnemonic, "fcomip") == 0 || id == X86_INS_FUCOMI || std::strcmp(insn->mnemonic, "fucomip") == 0) {
            const auto lhs = f.fpu[f.fpu_top], rhs = f.fpu[(f.fpu_top + static_cast<unsigned>(ops[0].imm)) & 7];
            f.eflags &= ~0x8c1u;
            if (std::isnan(lhs) || std::isnan(rhs)) f.eflags |= 0x41;
            else if (lhs > rhs) f.eflags &= ~1u;
            else if (lhs < rhs) f.eflags |= 1;
            else f.eflags |= 0x40;
            if (std::strcmp(insn->mnemonic, "fcomip") == 0 || std::strcmp(insn->mnemonic, "fucomip") == 0) static_cast<void>(fpop());
            continue;
        }
        if (id == X86_INS_FNSTSW) { write_register(X86_REG_AX, f.eflags & 0x4500, 2); continue; }
        if (id == X86_INS_SAHF) { f.eflags = (f.eflags & ~0xd5u) | (f.regs[0] & 0xd5); continue; }
        if (id == X86_INS_FNSTCW) { memory.write(address_of(ops[0]), 0x37f, 2); continue; }
        if (id == X86_INS_FLDCW) { continue; }
        if (id == X86_INS_INT3) fail("compiled INT3 at " + hex8(static_cast<std::uint32_t>(insn->address)));
        if (id == X86_INS_INT || id == X86_INS_INTO || id == X86_INS_UD2 || id == X86_INS_UD1) fail("compiled trap at " + hex8(static_cast<std::uint32_t>(insn->address)));
        fail("unsupported x86 " + std::string(insn->mnemonic) + " at " + hex8(static_cast<std::uint32_t>(insn->address)));
    }
    cs_free(insn, 1);
    cs_close(&handle);
}

void ScriptVM::invoke_import(std::uint32_t target) {
    const auto found = imports_->entries.find(target);
    if (found == imports_->entries.end()) fail("compiled call to unregistered import " + hex8(target));
    const auto& import = found->second;
    auto& f = *frame_;
    NativeMemory memory{*this, f, *objects_, {}};
    for (const auto& variable : services_.state.compiled_variables) {
        const auto address = read_word(services_.image.bytes, 5) + variable.data_relative_slot;
        const bool imported = std::any_of(services_.image.imports.begin(), services_.image.imports.end(),
                                         [&](const ScriptImport& candidate) { return candidate.slot_offset == address; });
        if (!imported && services_.state.vars.contains(variable.name)) memory.variables[address] = services_.state.vars[variable.name].value.data();
    }
    const auto arg = [&](unsigned index) { return memory.read(f.regs[4] + index * 4, 4); };
    const auto result = [&](std::uint32_t value) { f.regs[0] = value; };
    if (import.name == "str_cpy") {
        const auto dest = arg(0), source = arg(1);
        if (auto* object = objects_->strings.object(dest)) {
            const auto text = memory.text(source);
            object->owned.assign(text.begin(), text.end()); object->owned.push_back(0);
            object->capacity = static_cast<std::int32_t>(object->owned.size());
        }
        result(dest);
        return;
    }
    if (import.name == "str_cmpi") { result(ascii_stricmp(memory.text(arg(0)), memory.text(arg(1))) != 0); return; }
    if (import.name == "str_create") {
        const auto text = memory.text(arg(0));
        auto* object = services_.state.objects.create<StringObject>(services_.core, services_.state.symbols, "", 2, 0x2000000, services_.state.string_list);
        if (!object) { result(0); return; }
        object->owned.assign(text.begin(), text.end()); object->owned.push_back(0);
        object->capacity = static_cast<std::int32_t>(object->owned.size());
        result(objects_->add(ObjectBinding::Kind::string, object, 0x20));
        return;
    }
    if (import.name == "ptr_remove") {
        if (auto* object = objects_->strings.object(arg(0))) { object->owned.assign(1, 0); object->external = {}; }
        result(0);
        return;
    }
    if (import.name == "str_len") { result(static_cast<std::uint32_t>(memory.text(arg(0)).size())); return; }
    if (import.name == "str_clip" || import.name == "str_trunc") {
        auto* object = objects_->strings.object(arg(0));
        if (!object) { result(0); return; }
        auto text = std::string(object->text());
        const auto value = static_cast<std::int32_t>(arg(1));
        if (import.name == "str_clip") text = value <= 0 ? text : text.substr(std::min<std::size_t>(text.size(), static_cast<std::size_t>(value)));
        else text.resize(std::min<std::size_t>(text.size(), static_cast<std::size_t>(std::max(value, 0))));
        object->owned.assign(text.begin(), text.end()); object->owned.push_back(0);
        object->capacity = static_cast<std::int32_t>(object->owned.size());
        result(arg(0));
        return;
    }
    if (import.name == "str_to_asc") { const auto text = memory.text(arg(0)); result(text.empty() ? 0 : static_cast<std::uint8_t>(text[0])); return; }
    if (import.name == "str_to_num") {
        const auto value = std::strtof(memory.text(arg(0)).c_str(), nullptr);
        result(static_cast<std::uint32_t>(static_cast<std::int32_t>(value * 1024.0f)));
        return;
    }
    if (import.name == "integer") { const auto value = static_cast<std::int32_t>(arg(0)); result(static_cast<std::uint32_t>(value / 1024 * 1024)); return; }
    if (import.name == "fraction") {
        const auto value = static_cast<std::int32_t>(arg(0));
        const auto whole = value / 1024 * 1024;
        result(static_cast<std::uint32_t>(value - whole));
        return;
    }
    if (import.name == "minv") { result(std::min(arg(0), arg(1))); return; }
    if (import.name == "maxv") { result(std::max(arg(0), arg(1))); return; }
    if (import.name == "vector") {
        std::array<GameValue, 3> vector{static_cast<GameValue>(arg(0)), static_cast<GameValue>(arg(1)), static_cast<GameValue>(arg(2))};
        const auto address = objects_->strings.buffer(std::string_view(reinterpret_cast<const char*>(vector.data()), sizeof vector));
        result(address);
        for (unsigned i = 0; i < 3; ++i) memory.write(address + i * 4, static_cast<std::uint32_t>(vector[i]), 4);
        return;
    }
    if (import.name == "vec_set") {
        for (unsigned i = 0; i < 3; ++i) memory.write(arg(0) + i * 4, memory.read(arg(1) + i * 4, 4), 4);
        result(arg(0));
        return;
    }
    if (import.name == "random_seed") {
        static std::uint32_t state = 1;
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        result(static_cast<std::uint32_t>(legacy_random_seed(state, static_cast<GameValue>(arg(0)), static_cast<std::uint32_t>(now / 1000), static_cast<std::uint32_t>(now))));
        return;
    }
    if (import.name == "sys_getstr" || import.name == "sys_setstr") {
        const auto path = memory.text(arg(0)), key = memory.text(arg(1));
        const auto file = services_.core.script.save_dir.empty() ? services_.core.work_dir / "ack_registry.txt" : std::filesystem::path(services_.core.script.save_dir) / "ack_registry.txt";
        std::unordered_map<std::string, std::string> values;
        {
            std::ifstream in(file);
            std::string line;
            while (std::getline(in, line)) {
                const auto split = line.find('=');
                if (split != std::string::npos) values[line.substr(0, split)] = line.substr(split + 1);
            }
        }
        const auto id = path + "\\" + key;
        if (import.name == "sys_getstr") {
            const auto registry_entry = values.find(id);
            if (registry_entry == values.end()) { result(0); return; }
            if (auto* object = objects_->strings.object(arg(2))) {
                object->owned.assign(registry_entry->second.begin(), registry_entry->second.end()); object->owned.push_back(0);
            }
            result(1);
            return;
        }
        values[id] = objects_->strings.object(arg(2)) ? objects_->strings.object(arg(2))->text() : memory.text(arg(2));
        std::ofstream out(file);
        if (!out) fail("sys_setstr: cannot write native registry");
        for (const auto& [entry_name, entry_value] : values) out << entry_name << '=' << entry_value << '\n';
        result(1);
        return;
    }
    if (import.name == "video_set" || import.name == "video_switch") {
        services_.video_set(static_cast<std::int32_t>(arg(0)), static_cast<std::int32_t>(arg(1)),
                            static_cast<std::int32_t>(arg(2)), static_cast<std::int32_t>(arg(3)));
        result(1);
        return;
    }
    if (import.name == "wait") {
        f.waiting = true;
        const auto payload_size = 13 * 4 + f.fpu.size() * sizeof(long double) + f.calls.size() * 4;
        f.wait_state.resize(payload_size);
        std::size_t at = 0;
        const auto put = [&](std::uint32_t value) { std::memcpy(f.wait_state.data() + at, &value, 4); at += 4; };
        put(f.eip); for (const auto value : f.regs) put(value);
        put(f.eflags); put(f.function); put(f.fpu_top);
        for (const auto value : f.fpu) { std::memcpy(f.wait_state.data() + at, &value, sizeof(long double)); at += sizeof(long double); }
        put(static_cast<std::uint32_t>(f.calls.size())); for (const auto value : f.calls) put(value);
        ContinuationFunction function{
            .function_identity = reinterpret_cast<std::uintptr_t>(this),
            .resume_identity = f.eip,
            .resume_displacement = 0,
            .function_name_identity = f.function,
            .entry = &ScriptVM::resume,
            .source_function_identity = f.function};
        const auto admission = services_.continuations.wait(static_cast<GameValue>(arg(0)), function,
            {reinterpret_cast<const std::byte*>(f.wait_state.data()), f.wait_state.size()});
        if (admission != ContinuationAdmission::appended) fail("1000fa00: continuation admission failed");
        ++pending_;
        result(0);
        return;
    }
    if (import.name == "proc_status") {
        result(f.function == arg(0) || std::find(f.calls.begin(), f.calls.end(), arg(0)) != f.calls.end());
        return;
    }
    if (import.name == "level_load") {
        result(services_.level_load(memory.text(arg(0))) ? 1u : 0u);
        return;
    }
    if (import.name == "printf") {
        services_.core.status("%s", memory.text(arg(0)).c_str());
        result(0);
        return;
    }
    if (import.name == "sys_exit") {
        services_.core.exit_requests |= 0x40;
        result(0x400);
        return;
    }
    if (import.name == "draw_textmode") fail("1001f910: draw_textmode native render path is not ported");
    fail((import.engine_target ? hex8(import.engine_target) : import.name) + ": native import is not ported: " + import.name);
}

void ScriptVM::resume(Continuation&, const ContinuationFunction& function, std::span<std::byte> payload) noexcept {
    auto& vm = *reinterpret_cast<ScriptVM*>(function.function_identity);
    auto& f = *vm.frame_;
    const auto* bytes = payload.data();
    std::size_t at = 0;
    const auto get = [&] {
        std::uint32_t value;
        std::memcpy(&value, bytes + at, 4); at += 4;
        return value;
    };
    f.eip = get(); for (auto& value : f.regs) value = get();
    f.eflags = get(); f.function = get(); f.fpu_top = get();
    for (auto& value : f.fpu) { std::memcpy(&value, bytes + at, sizeof(long double)); at += sizeof(long double); }
    const auto count = get();
    f.calls.assign(count, 0);
    for (auto& value : f.calls) value = get();
    f.waiting = false;
    --vm.pending_;
    vm.running_ = true;
    vm.run();
}
} // namespace supercan::engine
