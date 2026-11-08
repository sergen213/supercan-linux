#include "engine/script_text.hpp"

#include <algorithm>
#include <stdexcept>

namespace supercan::engine {
namespace {
[[noreturn]] void unported(const char* what) { throw std::runtime_error(what); }

unsigned char fold(unsigned char c) { return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c + 32) : c; }

// 10024130 tables. W (10223000): " \n\t\r\b\f" -> " \n    ". S (102207d0):
// ":<=>,;/{} \"[]()" -> ":<=>,; {} \"[]()" ('/' echoes as a blank).
constexpr std::array<char, 128> table(std::string_view from, std::string_view to) {
    std::array<char, 128> result{};
    for (std::size_t i = 0; i < from.size(); ++i) result[static_cast<unsigned char>(from[i])] = to[i];
    return result;
}
constexpr auto white = table(" \n\t\r\b\f", " \n    ");
constexpr auto special = table(":<=>,;/{} \"[]()", ":<=>,; {} \"[]()");

// Static special-token strings pushed by 10024e80 (type 7, or type 0 for '/').
constexpr std::array<const char*, 10> static_tokens{"(", ")", ",", "<", "=", ">", "[", "]", "/", ""};

constexpr std::size_t slot_count = 0x400;      // 1021f7d0 slots, 1021e7d0 types
constexpr std::size_t echo_capacity = 0x2712;  // 102208e8 .. 10222ffa
constexpr std::size_t condition_depth = 0x3f;  // local_44[64]

class Interpreter {
public:
    Interpreter(std::string text, std::uint32_t mode, ScriptCells& cells, const ScriptServices& services)
        : buf_(std::move(text)), cells_(cells), services_(services), mode_(mode) {}
    int run();
private:
    // A slot holds either an offset into buf_ (>= 0) or -(static index + 1); 0 slot = empty.
    struct Slot { bool used{}; std::ptrdiff_t ref{}; };
    const char* text(const Slot& slot) const {
        return slot.ref >= 0 ? buf_.c_str() + slot.ref : static_tokens[static_cast<std::size_t>(-slot.ref - 1)];
    }
    void error(const char* message, const char* detail = nullptr, const char* extra = nullptr) {
        services_.error(message, detail, extra);
    }
    unsigned char at(std::size_t i) const {
        if (i > end_) unported("10024460: WDL scan reads past the script text end (unterminated string)");
        const auto c = static_cast<unsigned char>(buf_[i]);
        if (c >= 0x80) unported("10024460: WDL byte >= 0x80 indexes before the 10223000/102207d0 tables");
        return c;
    }
    void echo() { // *10223134++ while below 10222ffa
        if (echo_ >= 0 && static_cast<std::size_t>(echo_) < echo_capacity) ++echo_;
    }
    void push(std::ptrdiff_t ref, std::uint32_t type) {
        slots_[slot_] = {true, ref};
        types_[slot_] = type;
        if (slot_ < slot_count - 1) ++slot_;
        slots_[slot_] = {};
    }
    // 10024460: returns the byte the caller switches on.
    unsigned char read_char();
    void read_string(); // 10024250
    int tokenize();     // 10024e80
    const char* substitute(const char* token);  // 10024980
    const char* next_token();                   // 10024d60
    int keyword();                              // 10025340
    int parameter();                            // 10025370
    int raw_parameter();                        // 10025420
    int conditional();                          // 10025660
    int statement_handlers();                   // PTR_FUN_101e1ab4 chain
    void builtin_keyword();                     // 10025880 BIND .. RESOURCE

    std::string buf_;
    ScriptCells& cells_;
    const ScriptServices& services_;
    std::uint32_t mode_;
    std::size_t cur_{}, end_{};                 // 10223130, 102208e4
    std::array<Slot, slot_count> slots_{};
    std::array<std::uint32_t, slot_count> types_{};
    std::size_t slot_{};                        // 1022310c
    std::uint32_t token_type_{};                // 1022311c
    bool raw_{};                                // 10223138
    std::uint8_t param_required_{1};            // 102208d8
    std::ptrdiff_t echo_{-1};                   // 10223134 (-1 = null)
    bool in_parens_{};                          // 10200a4c
    std::string keyword_;                       // 10223108
    std::string parameter_;                     // 10223120
    std::array<std::uint8_t, condition_depth + 1> condition_{}; // local_44
    std::size_t top_{};                         // PTR_DAT_101e1a90 - local_44
    int status_{};                              // local_5c
};

unsigned char Interpreter::read_char() {
    std::size_t i = cur_;
    if (white[at(i)]) {
        do {
            if (buf_[i] == '\n') buf_[i] = ' ';
            if (echo_ >= 0) echo();
            ++i;
        } while (white[at(i)]);
        if (cur_ != i) buf_[cur_] = 0;
    }
    cur_ = i;
    if (echo_ < 0) echo_ = 0;
    if (at(i) == 0) return 0;
    for (;;) {
        const unsigned char c = at(cur_);
        if (special[c]) { echo(); buf_[cur_] = 0; return c; }
        if (white[c]) { echo(); buf_[cur_] = 0; return 0; }
        echo();
        if (cur_ == i) push(static_cast<std::ptrdiff_t>(cur_), 0);
        ++cur_;
        if (at(cur_) == 0) return 0;
    }
}

void Interpreter::read_string() {
    std::size_t dst = cur_;
    while (at(cur_) != 0) {
        unsigned char c = at(cur_);
        if (c == '"') { echo(); buf_[cur_] = 0; buf_[dst] = 0; return; }
        if (c == '\\') {
            ++cur_;
            const unsigned char next = at(cur_);
            buf_[dst] = next == '"' ? '"' : next == '\\' ? '\\' : next == 'n' ? '\n' : '\0';
        } else buf_[dst] = static_cast<char>(c);
        if (echo_ >= 0 && static_cast<std::size_t>(echo_) >= echo_capacity) error("String length", "<statement echo>");
        else echo();
        ++cur_;
        ++dst;
    }
}

int Interpreter::tokenize() {
    slot_ = 0;
    slots_[0] = {};
    echo_ = -1;
    in_parens_ = false;
    for (;;) {
        const unsigned char c = read_char();
        bool done = false;
        switch (c) {
        case 0:
            if (cur_ == end_) { slot_ = 0; return -1; }
            break;
        case '"':
            ++cur_;
            push(static_cast<std::ptrdiff_t>(cur_), 1);
            read_string();
            break;
        case '(': push(-1, 7); in_parens_ = true; break;
        case ')': push(-2, 7); break;
        case ',': if (in_parens_) push(-3, 7); break;
        case '<': push(-4, 7); break;
        case '=': push(-5, 7); in_parens_ = true; break;
        case '>': if (slot_ > 0) types_[slot_ - 1] = 2; push(-6, 7); break;
        case '[': push(-7, 7); break;
        case ']': if (slot_ > 0) types_[slot_ - 1] = 4; push(-8, 7); break;
        case '/':
            if (at(cur_ + 1) == '/') {
                ++cur_;
                while (at(cur_) != 0 && buf_[cur_] != '\n') ++cur_;
            } else if (buf_[cur_ + 1] == '*') {
                ++cur_;
                while (at(cur_) != 0) {
                    if (buf_[cur_] == '*' && at(cur_ + 1) == '/') { ++cur_; break; }
                    ++cur_;
                }
            } else push(-9, 0);
            break;
        case ':':
            buf_[cur_] = ':';
            ++cur_;
            break;
        case ';': done = true; break;
        case '{':
            done = true;
            if (condition_[top_] == 0) unported("10024e80: WDL '{' block (102208dc brace definitions)");
            break;
        case '}':
            done = true;
            if (slots_[0].used) error("Script error", nullptr, "last line");
            if (condition_[top_] == 0) unported("10024e80: WDL '}' block close (102208dc brace definitions)");
            break;
        default: break;
        }
        ++cur_;
        if (done) { slot_ = 0; return 0; }
    }
}

const char* Interpreter::substitute(const char* token) {
    if (*token == 0) return "";
    for (const auto& node : cells_.defines.nodes())
        if (ascii_stricmp(node.name, token) == 0) {
            if (token_type_ != 4) token_type_ = node.type;
            return node.value.c_str();
        }
    return token;
}

const char* Interpreter::next_token() {
    while (slots_[slot_].used && slot_ < slot_count - 1) {
        token_type_ = types_[slot_];
        if (token_type_ == 7) { ++slot_; continue; }
        const char* token = text(slots_[slot_++]);
        return !raw_ && token_type_ != 1 ? substitute(token) : token;
    }
    return nullptr;
}

int Interpreter::keyword() {
    const char* token = next_token();
    param_required_ = 1;
    keyword_ = token ? token : "";
    return token ? 1 : 0;
}

int Interpreter::parameter() {
    const char* token = next_token();
    parameter_ = token ? token : "";
    if (!token) {
        if (param_required_ == 1) error("Bad or missing parameter");
        param_required_ = 1;
        return -1;
    }
    param_required_ = 1;
    return 0;
}

int Interpreter::raw_parameter() {
    raw_ = true;
    const int result = parameter();
    raw_ = false;
    return result;
}

int Interpreter::conditional() {
    if (ascii_stricmp(keyword_, "ENDIF") == 0) {
        if (top_ == 0) { error("Bad or missing parameter"); return -1; }
        --top_;
        return 1;
    }
    if (ascii_stricmp(keyword_, "IFELSE") == 0) {
        if (top_ == 0) unported("10025660: top-level IFELSE reads the byte below local_44");
        condition_[top_] = static_cast<std::uint8_t>(condition_[top_ - 1] == 1 ? 1 : condition_[top_] == 0);
        return 1;
    }
    const bool ifdef = ascii_stricmp(keyword_, "IFDEF") == 0;
    if (ifdef || ascii_stricmp(keyword_, "IFNDEF") == 0) {
        raw_parameter();
        if (top_ + 1 >= condition_depth) { error("Bad or missing parameter", "too many IFDEFs"); top_ = condition_depth; return -1; }
        ++top_;
        if (condition_[top_ - 1] != 0) { condition_[top_] = 1; return 1; }
        condition_[top_] = 0;
        const bool found = !parameter_.empty() && cells_.defines.find(parameter_) != nullptr;
        if (ifdef ? !found : found) condition_[top_] = 1;
        return 1;
    }
    if (condition_[top_] != 0) return 2;
    if (ascii_stricmp(keyword_, "DEFINE") == 0) {
        if (raw_parameter() != 0) return 1;
        const std::string name = parameter_;
        param_required_ = 0;
        if (raw_parameter() != 0) parameter_ = name;
        cells_.defines.define(name, parameter_, token_type_);
        return 1;
    }
    if (ascii_stricmp(keyword_, "UNDEF") == 0) {
        if (parameter() != 0) return -1;
        cells_.defines.undefine(parameter_);
        return 1;
    }
    return 0;
}

int Interpreter::statement_handlers() {
    // 10025630: 1022afec&2 swallows every statement.
    if (cells_.parse_flags & 2) {
        while (next_token()) {}
        return 1;
    }
    struct Claim { const char* address; std::array<const char*, 8> keywords; };
    static constexpr std::array<Claim, 8> claims{{
        {"1002b280", {"VAR_INFO", "VAR_NSAVE", "VAR"}},
        {"10015ab0", {"BMAP"}},
        {"10029290", {"SOUND"}},
        {"1002b590", {"STRING"}},
        {"10015960", {"FONT"}},
        {"10002bd0", {"MAIN", "render_sky", "render_world", "render_entities", "render_solid"}},
        {"100041e0", {"FUNCTION", "DLLFUNCTION"}},
        {"100293d0", {"ENTITY*", "ACTION*", "FUNCTION*", "PANEL*", "VIEW*", "STRING*", "BMAP*", "MATERIAL*"}},
    }};
    for (const auto& claim : claims) {
        const bool event = claim.address == std::string_view("10002bd0") &&
            keyword_.size() >= 3 && fold(static_cast<unsigned char>(keyword_[0])) == 'o' &&
            fold(static_cast<unsigned char>(keyword_[1])) == 'n' && keyword_[2] == '_';
        bool claimed = event;
        for (const char* name : claim.keywords) claimed = claimed || (name && ascii_stricmp(keyword_, name) == 0);
        if (claimed)
            throw std::runtime_error(std::string("WDL keyword ") + keyword_ + " is handled by unported " + claim.address);
    }
    return 0;
}

void Interpreter::builtin_keyword() {
    const auto is = [&](const char* name) { return ascii_stricmp(keyword_, name) == 0; };
    const bool active = (cells_.parse_flags & 2) == 0;
    const auto copy_dir = [&](std::string& target) {
        if (parameter_.size() < 0x7f) { target = parameter_; return true; }
        error("String length");
        return false;
    };
    if (is("BIND") || is("LEVEL")) parameter();
    else if (is("SAVEDIR")) { if (parameter() == 0 && active && cells_.save_dir.empty()) copy_dir(cells_.save_dir); }
    else if (is("PLUGINDIR")) {
        if (parameter() == 0 && active && copy_dir(cells_.plugin_dir)) cells_.plugin_dir_set = 1;
    } else if (is("#include")) error("Script error", "- invalid .C code in .WDL script!");
    else if (is("INCLUDE")) unported("10025880: WDL INCLUDE (load_script_text/load_link_application recursion)");
    else if (is("PRINT")) { if (parameter() == 0 && active && cells_.print_enabled) services_.status(parameter_); }
    else if (is("HALT")) {}
    else if (is("PATH")) { if (parameter() == 0 && active) services_.add_path(parameter_); }
    else if (is("RESOURCE")) { if (parameter() == 0 && active) services_.register_archive(parameter_); }
    else error("Keyword unknown", keyword_.c_str());
}

int Interpreter::run() {
    const std::uint32_t saved_flags = cells_.parse_flags;
    cells_.parse_flags = (cells_.parse_flags & 0xfffffbfbu) | mode_;
    // 10024640
    param_required_ = 1;
    buf_.resize(std::char_traits<char>::length(buf_.c_str())); // 10024640 strlen end
    end_ = buf_.size();
    cur_ = 0;
    buf_.push_back(0);
    if (cells_.parse_flags & 4) unported("10025880: 1022afec&4 mode (10023fa0)");
    if (cells_.parse_flags & 0x400) unported("10025880: 1022afec&0x400 mode (10016e90)");
    if (cells_.parse_flags & 0x800) unported("10025880: 1022afec&0x800 mode (1001d990)");
    for (;;) {
        param_required_ = 1;
        if (cells_.error_count > 0 || tokenize() == -1) break;
        if (keyword() != 0) {
            const int handled = conditional();
            if (handled == 0) {
                // 102208dc stays 0: '{' blocks throw in the tokenizer, and
                // 1022afec&0xc04 cannot be set here (the run() guards throw).
                int result = statement_handlers();
                if (result == 0) builtin_keyword();
            } else if (handled == 1 && slots_[slot_].used &&
                       special[static_cast<unsigned char>(*text(slots_[slot_]))] == 0) {
                error("Wrong or missing ',;'");
            }
        }
        if (status_ == -2) break;
    }
    if (cells_.abort_parse == 0) {
        if ((cells_.parse_flags & 0xc04) == 0 && slots_[0].used) error("Script error", "missing bracket");
        if (top_ != 0) error("Bad or missing parameter", "ifdef");
    }
    cells_.parse_flags = saved_flags;
    return status_;
}
} // namespace

int DefineTable::define(std::string_view name, std::string_view value, std::uint32_t type) {
    if (name.empty() || value.empty()) return -1;
    auto found = std::find_if(nodes_.begin(), nodes_.end(), [&](const Define& node) { return ascii_stricmp(node.name, name) == 0; });
    Define* node;
    if (found == nodes_.end()) {
        nodes_.insert(nodes_.begin(), Define{std::string(name), {}, 0, 0});
        node = &nodes_.front();
    } else {
        if (found->flag == 1) return 0;
        node = &*found;
    }
    node->value = std::string(value);
    node->type = type;
    if (type == 3) { node->flag = 1; node->type = 0; }
    else if (type == 10) { node->flag = 4; node->type = 0; }
    return 0;
}

const Define* DefineTable::find(std::string_view name) const {
    for (const auto& node : nodes_) if (ascii_stricmp(node.name, name) == 0) return &node;
    return nullptr;
}

void DefineTable::undefine(std::string_view name) {
    nodes_.erase(std::remove_if(nodes_.begin(), nodes_.end(), [&](const Define& node) { return ascii_stricmp(node.name, name) == 0; }), nodes_.end());
}

int ascii_stricmp(std::string_view left, std::string_view right) {
    for (std::size_t i = 0;; ++i) {
        const int a = i < left.size() ? fold(static_cast<unsigned char>(left[i])) : 0;
        const int b = i < right.size() ? fold(static_cast<unsigned char>(right[i])) : 0;
        if (a != b || a == 0) return a - b;
    }
}

int interpret_wdl(std::string text, std::uint32_t mode, ScriptCells& cells, const ScriptServices& services) {
    return Interpreter(std::move(text), mode, cells, services).run();
}
} // namespace supercan::engine
