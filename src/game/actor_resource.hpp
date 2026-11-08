#pragma once

#include "assets/model.hpp"
#include "assets/resource.hpp"
#include "game/actor_memory.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <optional>
#include <vector>

struct SDL_Surface;

namespace supercan {
// acknex.dll 10077890/100778d0. Pixels are 8-bit indices or interleaved BGR;
// the 8-bit palette is 256 RGB triples, as stored by 10076870.
struct ActorPcxImage {
    std::uint32_t width{}, height{};
    std::uint8_t planes{};
    std::vector<std::uint8_t> pixels, palette;
};
std::uint32_t pcx_size(std::span<const std::uint8_t> source) noexcept;
bool decode_pcx(std::span<const std::uint8_t> source, ActorPcxImage& out);


struct ActorDdsFormat {
    std::array<std::uint32_t, 9> words;
};
struct ActorDdsFormatInfo {
    std::uint32_t format, category, bits_per_pixel;
};
struct ActorResourceConfig {
    std::filesystem::path root;
    std::vector<std::string_view> ordered_archive_stems;
    std::uint32_t cache_configuration, persistent_prefix, initial_cache_count;
    std::uint32_t model_flags;
    // DAT_101e130c snapshot consumed by the canonical MDL loader 10070660.
    std::uint32_t engine_flags;
    // *DAT_1020be90 snapshot read by 10070660's weight binder (influence cap >>10).
    std::int32_t bone_weight_limit_raw;
    // Live CRT runtime word 105d39a8 consumed by sqrt 10155040 (caller-authored).
    std::uint32_t math_runtime_mode;
    bool vector_copy;
    // Installed mutable identities: both spans and the fallback pointee must
    // outlive ActorResources; caller mutations remain visible to metadata reads.
    std::span<ActorDdsFormat> dds_formats;
    std::span<ActorDdsFormatInfo> dds_format_info;
    ActorDdsFormatInfo* dds_fallback;
};
struct ActorResourceCacheState {
    std::byte* base{};
    std::uint32_t configuration{}, persistent_prefix{}, count{}, clear_flag{};
    std::uint32_t temporary_first{}, temporary_second{};
};

// Imported MDL: the Original canonical runtime G published at identity()+0x78
// (10070660; see game/actor_canonical.hpp). No native-parser admission/copy.
class ActorModelResource {
public:
    const ResourceData& source() const noexcept { return source_; }
    const void* identity() const noexcept { return identity_; }
    const std::byte* geometry() const noexcept;
    const char* name() const noexcept { return reinterpret_cast<const char*>(identity_ + 16); }
    std::uint32_t flags() const noexcept;
    std::uint32_t borrowers() const noexcept { return borrowers_; }
    void borrow();
    void unborrow();
private:
    friend class ActorResources;
    std::byte* identity_{};
    std::uint32_t borrowers_{};
    std::string acquisition_name_;
    ResourceData source_;
    std::vector<void*> allocations_; // G, its arrays/frames, then the G+58 receiver
    bool ready_{};
};
struct ActorDdsMetadata {
    std::uint32_t width, height, depth, mip_levels, format, resource_type, file_type;
};
struct ActorSpriteInput {
    std::uint32_t initial_flags;
    // Source-visible decoder modifiers are explicit live native state.
    std::uint32_t* texture_option;      // *DAT_1020be74
    bool retain_acquisition;
    // 100149c0 TGA gates (signed Q10), read only where the source reaches them:
    const std::int32_t* alpha_depth;    // *DAT_102254a8 (D3D_ALPHADEPTH): 32-bit mode2/4, convert gate
    const std::int32_t* v1020be24;      // *DAT_1020be24: 10076f70 16-bit convert gate
};
struct ActorSpritePixels {
    std::int32_t width, height;
    std::uint32_t bytes_per_pixel;
    std::span<const std::uint8_t> source;
    std::uint32_t native_pixel_format; // Explicit SDL format; not inferred from byte count.
};
struct ActorSpriteDescriptor {
    std::uint32_t* words{}; // 100-byte source scalar storage; pointers below remain native.
    const char* name{};
    void* pixels{}; // DDS: encoded acquisition copy. TGA/native: rows in the resource pixel format.
    SDL_Surface* receiver{};
};
class ActorSpriteResource {
public:
    const void* identity() const noexcept { return identity_; }
    const char* name() const noexcept { return reinterpret_cast<const char*>(identity_ + 16); }
    std::span<const std::uint32_t, 31> words() const noexcept;
    const ActorSpriteDescriptor* descriptor() const noexcept { return published_; }
    // Required decoded access: unsupported encoded DDS remains ready, but throws here.
    const Image& image() const;
    // SDL format of decoded descriptor pixels; 0 for the encoded (F highbit) path.
    std::uint32_t pixel_format() const noexcept { return pixel_format_; }
    const ResourceData& acquisition() const noexcept { return acquisition_; }
    const ActorDdsMetadata& metadata() const noexcept { return metadata_; }
    std::uint32_t borrowers() const noexcept { return borrowers_; }
    bool ready() const noexcept { return ready_; }
    void borrow();
    void unborrow();
    const ActorSpriteDescriptor* attempted_descriptor() const noexcept {
        return descriptors_.empty() ? nullptr : descriptors_.back().get();
    }
private:
    friend class ActorResources;
    std::byte* identity_{};
    std::uint32_t borrowers_{};
    std::string acquisition_name_;
    ResourceData acquisition_;
    mutable std::optional<Image> image_;
    ActorDdsMetadata metadata_{};
    std::uint32_t pixel_format_{};
    ActorSpriteDescriptor* published_{};
    std::vector<std::uint8_t> palette_; // PCX 8-bit RGB palette
    std::vector<std::unique_ptr<ActorSpriteDescriptor>> descriptors_;
    std::vector<void*> allocations_;
    bool ready_{};
};
// Engine cells the WMB branch 1006f750(name,mode)->1006f4d0->1006ef30 reads or writes,
// named by source address. All caller-owned live state, never Original defaults.
// gXXXX: global word; vXXXX: engine variable cell the source reaches via *DAT_XXXX.
struct ActorWorldEngine {
    std::uint32_t g1022be00, g1022be04, g1022be0c, g1022be18, g1022be1c; // mode4 clears; INFO sets be04/be0c
    std::uint32_t g1022be20;               // mode4: converted entity storage pointer word
    std::uint32_t g1022bdf0, g1022bdf8;    // mode4 1006e430 path storage pointer words
    std::int32_t g1022bdf4, g1022bdfc;     // mode4 path counters (zeroed by 1006e4a0)
    const std::int32_t* v1020bee4;         // 1006e430 path capacity (Q10)
    std::int32_t* v1020bec4;               // INFO sun angles [2] (Q10)
    std::int32_t* v1020bec0;               // INFO sun color [3]
    std::int32_t* v1020bd9c;               // INFO ambient color [3]
    const std::int32_t* v1020bbc8;        // INFO color gate (>= 0x1c00)
    const std::uint32_t* v1020bc08;        // diagnostic verbosity (&0x800)
    const std::uint32_t* v1020bde0;        // 1006f4d0 material gate (&0x800)
    std::array<std::uint32_t, 5> g105bca6c; // fog color words 105bca6c..105bca7c
    std::array<std::int32_t*, 4> fog_vectors; // *10225b20, *1022556c, *102256e8, *10225a78 [3]
    // mode4 hull bounds exchange: *10225b30/*10225570 (hull0 max/min), *10225b2c/*10225a2c (hull1).
    std::array<std::int32_t*, 4> hull_vectors;
    std::array<std::uint8_t, 768>* palette; // 105bca8c buffer
    std::uint32_t g1020c65c;               // render wrapper (1006a780 gate)
    std::uint32_t g10200a84;               // progress event (1001a540 gate, with DAT_101e130c&0x400000)
    std::uint32_t g10228fbc, g1022afb8;    // 10035ce0 device gates; 1022afb8==0 also 10019520 console echo
    std::array<float, 3> default_scale;    // 101f4e9c..101f4ea4 OLD_ENTITY scale replacement
    bool conversion_sse2;                  // live CRT word 105d4680: 10153b20 path selection
};
// WMB cache record: identity()+0x5c..+0x70 float bounds, +0x78 the 0x15c descriptor
// (+8 entity count, +c 0x174 records, +90/+94 mesh records). Arena storage is retired
// by retire()/reset_arena; mode4 path storage (g1022bdf0/bdf8) is engine-owned.
class ActorWorldResource {
public:
    const std::byte* identity() const noexcept { return identity_; }
    const std::byte* descriptor() const noexcept;
    const char* name() const noexcept { return reinterpret_cast<const char*>(identity_ + 16); }
    std::uint32_t flags() const noexcept;
    std::uint32_t borrowers() const noexcept { return borrowers_; }
    void borrow();
    void unborrow();
private:
    friend class ActorResources;
    std::byte* identity_{};
    std::uint32_t borrowers_{};
    std::vector<void*> allocations_;
    bool ready_{};
};

// Memory must outlive this owner and every body must release its borrower first.
class ActorResources {
public:
    ActorResources(ActorMemory& memory, ActorResourceConfig config);
    ActorResources(ActorMemory& memory, ActorResourceConfig config, Resources& registered);
    ~ActorResources();
    ActorResources(const ActorResources&) = delete;
    ActorModelResource* find_model(std::string_view name) noexcept;
    ActorSpriteResource* find_sprite(std::string_view name) noexcept;
    ActorSpriteResource* find_sprite(const std::uint32_t* descriptor_words) noexcept;
    ActorWorldResource* find_world(std::string_view name) noexcept;
    ActorResources& operator=(const ActorResources&) = delete;
    ActorModelResource& import_model(std::string_view name);
    ActorSpriteResource& import_sprite(std::string_view name, ActorSpriteInput input);
    ActorSpriteResource& import_sprite_pixels(std::string_view name, ActorSpriteInput input,
                                            const ActorSpritePixels& pixels);
    // 1006f750(name,mode) WMB branch. Mode4 stops before 1006ef30's tail JMP 10047740:
    // the caller runs it next (order-equivalent; the 1006f4d0 tail does not touch its state).
    ActorWorldResource& import_world(std::string_view name, std::uint32_t mode, ActorWorldEngine& engine);
    void release_acquisition(ActorModelResource& resource);
    std::span<ActorDdsFormat> dds_formats() noexcept { return config_.dds_formats; }
    std::span<ActorDdsFormatInfo> dds_format_info() noexcept { return config_.dds_format_info; }
    std::uint32_t math_runtime_mode() const noexcept { return config_.math_runtime_mode; }
    ActorDdsFormatInfo& dds_fallback();
    // Native SDL ownership, separate from source descriptor words/D24.
    SDL_Surface* receiver(ActorSpriteResource& resource);
    // 1005d9f0 CPU lock for a mode3/4 producer owner entity; returns live G+58.
    const std::byte* lock_model(ActorModelResource& resource, void* entity);
    void retire(ActorModelResource& resource);
    void retire(ActorSpriteResource& resource, std::uint32_t mode);
    void retire(ActorWorldResource& resource);
    ActorResourceCacheState& cache() noexcept { return cache_; }
    // Reset does not revoke borrowers/storage. Actual slot reuse rejects live
    // borrowers, then retires storage; references to that old sidecar expire.
    void reset_cache();
    std::int32_t parse_count(const char* first_plus) const;
    void* copy_bytes(void* destination, const void* source, std::uint32_t count) const;
    ActorDdsMetadata dds_metadata(std::span<const std::uint8_t> source);
private:
    std::byte* find_record(std::string_view name) const noexcept;
    std::byte* cache_record(std::string_view name, std::uint32_t flags);
    void destroy(ActorModelResource& resource);
    void destroy(ActorSpriteResource& resource);
    void destroy(ActorWorldResource& resource);
    void convert_world(ActorWorldResource& resource, std::span<const std::uint8_t> file,
                       ActorWorldEngine& engine);
    ActorSpriteResource& create_sprite(std::string_view name, ActorSpriteInput input,
                                       const ActorSpritePixels* pixels);
    ActorMemory& memory_;
    ActorResourceConfig config_;
    std::vector<std::string> archive_names_;
    std::vector<std::string_view> archive_views_;
    Resources owned_resources_;
    Resources& resources_;
    ActorResourceCacheState cache_;
    std::vector<std::unique_ptr<ActorModelResource>> models_;
    std::vector<std::unique_ptr<ActorSpriteResource>> sprites_;
    std::vector<std::unique_ptr<ActorWorldResource>> worlds_;
};

} // namespace supercan
