#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// acknex.dll symbol table (10015b00/10015be0/10015ca0/10015c20, buckets 10210b14)
// and the generic named-object creator 10016170/10016080. Engine objects are
// native typed structs; each derived type documents the source offsets it
// models. The store owns every object for the engine lifetime.
namespace supercan::engine {

struct EngineCore;

// One 10210b14 bucket record: +0 next, +4 name, +8 flags, +0xc type, +0x10 data.
struct Symbol {
    Symbol* next{};
    std::string name;
    std::uint32_t flags{};
    std::uint32_t type{};
    void* data{};
};

// Common object header written by 10016170/10016080: +0 id word, +4 list next,
// +8 name (symbol-owned or caller string).
struct EngineObject {
    virtual ~EngineObject() = default;
    std::uint32_t id{};
    EngineObject* next{};
    std::string name;
};

// A source list head cell (e.g. 10228538 strings, 10211178 materials).
struct ObjectList {
    EngineObject* head{};
};

class SymbolTable {
public:
    // 10015ca0(name, type, data, mode): 0 new, -1 existing/invalid, -2 allocation.
    // last() is 10210b0c afterwards. Name errors report through core.script_error.
    int define(EngineCore& core, std::string_view name, std::uint32_t type, void* data, int mode);
    Symbol* last() const noexcept { return last_; }
    // 10015c20(name, type): lookup only (type mismatch with data reports, returns null).
    Symbol* find(EngineCore& core, std::string_view name, std::uint32_t type);
    std::uint32_t count() const noexcept { return count_; } // 10210b10
private:
    // 10015b00 bucket index, or -1 after reporting an invalid/too long name.
    int bucket(EngineCore& core, std::string_view name) const;
    std::vector<Symbol*> buckets_;                 // 10210b14 (0x500), lazily sized
    std::vector<std::unique_ptr<Symbol>> storage_;
    Symbol* last_{};
    std::uint32_t count_{};
};

class ObjectStore {
public:
    // 10016170(name, type, idbase, size, list, pre) for a native object type T.
    // Returns the existing object for a known symbol (unchanged unless pre), the
    // new object, or null when the symbol table refuses the name.
    template <class T>
    T* create(EngineCore& core, SymbolTable& symbols, std::string_view name, std::uint32_t type,
              std::uint32_t idbase, ObjectList& list, T* pre = nullptr) {
        return static_cast<T*>(create_object(core, symbols, name, type, idbase, list, pre,
                                             [] { return std::unique_ptr<EngineObject>(new T()); }));
    }
    // 10016080: link at list head with id = head ? idbase + (head->id & 0xfffff) + 1 : idbase + 1.
    static void link(EngineObject& object, ObjectList& list, std::uint32_t idbase);
private:
    using Factory = std::unique_ptr<EngineObject> (*)();
    EngineObject* create_object(EngineCore& core, SymbolTable& symbols, std::string_view name, std::uint32_t type,
                                std::uint32_t idbase, ObjectList& list, EngineObject* pre, Factory factory);
    std::vector<std::unique_ptr<EngineObject>> owned_;
};
} // namespace supercan::engine
