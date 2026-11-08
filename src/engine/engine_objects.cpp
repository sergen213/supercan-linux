#include "engine/engine_objects.hpp"

#include "engine/engine_core.hpp"

#include <algorithm>
#include <stdexcept>

namespace supercan::engine {
namespace {
// *101e1b10: the anonymous-object name used for '@'-prefixed names.
constexpr std::string_view anonymous = " ";
} // namespace

int SymbolTable::bucket(EngineCore& core, std::string_view name) const {
    if (name.empty()) return -1;
    if (name.size() >= 0x40) { core.script_error("String length", name.data()); return -1; }
    std::int32_t hash = 0;
    for (char raw : name.substr(0, 20)) {
        const unsigned char c = static_cast<unsigned char>(raw);
        std::int32_t weight = 0; // table 101e0f48: '+', digits, '_', letters (folded)
        if (c == '+' || c == '_' || (c >= '0' && c <= '9')) weight = c;
        else if (c >= 'A' && c <= 'Z') weight = c + 32;
        else if (c >= 'a' && c <= 'z') weight = c;
        else {
            core.script_error("Syntax error -", name.data(), "invalid character");
            return -1;
        }
        hash += weight;
    }
    if (hash > 0x500) hash -= 0x500;
    if (hash < 0) return 0;
    if (hash >= 0x500) hash = 0x4ff;
    return hash;
}

int SymbolTable::define(EngineCore& core, std::string_view name, std::uint32_t type, void* data, int mode) {
    last_ = nullptr;
    if (buckets_.empty()) buckets_.assign(0x500, nullptr); // 100387e0(0x1400)
    const int index = bucket(core, name);
    if (index < 0) return -1;
    Symbol* head = buckets_[static_cast<std::size_t>(index)];
    for (Symbol* sym = head; sym; sym = sym->next) { // 10015be0
        if (ascii_stricmp(sym->name, name) == 0) {
            sym->flags |= 1u;
            last_ = sym;
            if (type != 0 && sym->data != nullptr && sym->type != type) {
                core.script_error("Double definition", name.data());
                last_ = nullptr;
                return -1;
            }
            if (mode == 1) core.script_error("Double definition", name.data());
            return -1;
        }
    }
    auto sym = std::make_unique<Symbol>();
    sym->next = head;
    sym->name = std::string(name);
    sym->type = type;
    sym->data = data;
    buckets_[static_cast<std::size_t>(index)] = sym.get();
    ++count_; // 10210b10
    last_ = sym.get();
    storage_.push_back(std::move(sym));
    return 0;
}

Symbol* SymbolTable::find(EngineCore& core, std::string_view name, std::uint32_t type) {
    if (buckets_.empty()) return nullptr;
    const int index = bucket(core, name);
    if (index < 0) return nullptr;
    for (Symbol* sym = buckets_[static_cast<std::size_t>(index)]; sym; sym = sym->next)
        if (ascii_stricmp(sym->name, name) == 0) {
            sym->flags |= 1u;
            if (type != 0 && sym->data != nullptr && sym->type != type) {
                core.script_error("Wrong type", name.data());
                return nullptr;
            }
            return sym;
        }
    return nullptr;
}

void ObjectStore::link(EngineObject& object, ObjectList& list, std::uint32_t idbase) {
    object.id = list.head ? idbase + (list.head->id & 0xfffffu) + 1u : idbase + 1u;
    object.next = list.head;
    list.head = &object;
}

EngineObject* ObjectStore::create_object(EngineCore& core, SymbolTable& symbols, std::string_view name,
                                         std::uint32_t type, std::uint32_t idbase, ObjectList& list,
                                         EngineObject* pre, Factory factory) {
    core.error_stage = 2; // 1021e7c8
    if (!name.empty() && name[0] == '@') name = anonymous;
    Symbol* sym = nullptr;
    EngineObject* object = pre;
    if (!name.empty() && name != anonymous) {
        const int result = symbols.define(core, name, type, nullptr, 0);
        if (result == -2) return nullptr;
        sym = symbols.last();
        if (!sym) return nullptr;
        if (sym->data != nullptr && pre == nullptr) return static_cast<EngineObject*>(sym->data);
    }
    if (!object) {
        owned_.push_back(factory());
        object = owned_.back().get();
    }
    if (sym) { sym->data = object; object->name = sym->name; }
    else object->name = std::string(name);
    link(*object, list, idbase);
    if (pre) object->id |= 0x800000u;
    return object;
}
} // namespace supercan::engine
