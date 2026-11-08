#include "game/screen.hpp"

#include <bit>
#include <cerrno>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace supercan;
void check(bool value,const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct Environment {
    std::uint16_t cw;
    std::uint32_t mxcsr;
    Environment() {
        asm volatile("fnstcw %0; stmxcsr %1" : "=m"(cw),"=m"(mxcsr));
        const std::uint16_t original_default=0x027f;
        const std::uint32_t original_sse_default=0x1f80;
        asm volatile("fldcw %0; ldmxcsr %1" : : "m"(original_default),"m"(original_sse_default));
    }
    ~Environment() {
        asm volatile("fnclex; fldcw %0; ldmxcsr %1" : : "m"(cw),"m"(mxcsr));
    }
};
ScreenView orthographic() {
    ScreenView v;
    v.flags=0x80;
    v.size_x=4*1024; v.size_y=4*1024;
    v.arc=90*1024; v.aspect=1024;
    v.ortho_bounds={-2048,2048,-2048,2048};
    return v;
}
ScreenRenderInputs render() {
    ScreenRenderInputs r;
    r.video_width=640; r.video_height=480;
    r.projection_flags=4;
    return r;
}
void projection_and_depth() {
    // Independent original instruction-equation fixture: custom spans=(1,1),
    // integer width+1 gives denominators=(5,5); center=(1.5,1.5).
    const auto v=orthographic();
    const auto r=render();
    const ScreenNumericRuntime n;
    ScreenCache cache;
    check(prepare_screen(cache,{1,&v},r,n)==ScreenPrepareResult::refreshed,"prepare miss");
    check(cache.projection.horizontal_span==1 && cache.projection.vertical_span==1,"custom spans");
    check(cache.projection.denominator_x==5 && cache.projection.denominator_y==5,"integer width plus one");
    check(cache.projection.center_x==1.5f && cache.projection.center_y==1.5f,"pixel center minus half");
    check(cache.view.clip_near==1 && cache.view.clip_far==2,"near and far staged clamps");
    // Actual original camera_axis_zero row9 (CW027f) independently records
    // basis words3/7=80000000. Keep this assertion in optimized builds: an
    // underdeclared x87 scratch stack must not replace these with NaN/+zero.
    check(std::bit_cast<std::uint32_t>(cache.basis[3])==0x80000000u &&
          std::bit_cast<std::uint32_t>(cache.basis[7])==0x80000000u,"zero basis negative zero coefficients");
    struct Vector { FixedVector input,output; };
    const Vector cases[]={
        {{1536,1536,0},{1024,0,0}},
        {{1536,1536,204800},{205824,0,0}},
        {{1536,1536,-1024},{0,0,0}},
        {{4096,4096,0},{1024,-512,-512}},
        {{-1024,-1024,0},{1024,512,512}},
        {{4096,4096,1024},{2048,-1024,-1024}}
    };
    for (const auto& c:cases) {
        auto raw=c.input;
        check(unproject_screen(raw,cache,{1,nullptr},-1,r,n)==ScreenPrepareResult::unchanged,"hit reads no view fields");
        check(raw==c.output,"relative source equation");
        auto world=c.input;
        ScreenCache fresh;
        check(unproject_screen(world,fresh,{2,&v},0,r,n)==ScreenPrepareResult::refreshed,"world miss");
        check(world==c.output,"refresh repeated transform is not composition");
        auto warm=c.input;
        unproject_screen(warm,fresh,{2,nullptr},0,r,n);
        check(warm==world,"fresh and warm world paths agree");
    }
}
void identity_and_viewport() {
    auto v=orthographic();
    v.position={10240,-20480,30720};
    auto r=render();
    const ScreenNumericRuntime n;
    ScreenCache cache;
    FixedVector point{1536,1536,0};
    unproject_screen(point,cache,{1,&v},0,r,n);
    check(point==FixedVector{11264,-20480,30720},"position added after local transform");
    v.position={102400,204800,307200};
    v.size_x=20*1024; v.arc=-30*1024;
    r.video_width=0; r.extent_x=-8;
    point={1536,1536,0};
    check(unproject_screen(point,cache,{1,&v},0,r,n)==ScreenPrepareResult::unchanged,"same identity stale");
    check(point==FixedVector{11264,-20480,30720} && cache.viewport.right==4 && cache.view.arc==90,"same identity skips all render and field reads");
    v=orthographic(); v.position={102400,204800,307200}; r=render();
    point={1536,1536,0};
    unproject_screen(point,cache,{2,&v},0,r,n);
    check(point==FixedVector{103424,204800,307200},"new identity refreshes pose");
    v.pos_x=-1; v.pos_y=-1025; v.size_x=1; v.size_y=3072;
    r.extent_x=0; r.extent_y=-1;
    prepare_screen(cache,{3,&v},r,n);
    check(cache.viewport.left==-1 && cache.viewport.right==-1,"raw nonzero fractional size selects explicit SAR path");
    check(cache.viewport.top==-2 && cache.viewport.bottom==-1,"negative extent upper clips without lower clamp");
    v.size_x=0; v.size_y=0; v.pos_x=999999; v.pos_y=999999;
    r.extent_x=-20; r.extent_y=0;
    prepare_screen(cache,{4,&v},r,n);
    check(cache.viewport.left==0 && cache.viewport.top==0 && cache.viewport.right==-20 && cache.viewport.bottom==480,"fallback ignores position and uses any nonzero override");
    v=orthographic(); v.size_x=1000*1024; v.pos_x=20*1024;
    r=render();
    prepare_screen(cache,{5,&v},r,n);
    check(cache.viewport.right==1020,"explicit viewport not video clipped when override zero");
    r.extent_x=100;
    prepare_screen(cache,{6,&v},r,n);
    check(cache.viewport.right==100,"explicit viewport upper clips to override");
    cache.projection.ortho_extents={11,12,13,14};
    v.flags=0;
    prepare_screen(cache,{7,&v},r,n);
    check(cache.projection.ortho_extents==std::array<float,4>{11,12,13,14},"disabled ortho retains previous extents");
}
void conversion_boundaries() {
    auto v=orthographic();
    v.aspect=0;
    const auto r=render();
    ScreenNumericRuntime n;
    ScreenCache cache;
    FixedVector point{1536,1536,0};
    unproject_screen(point,cache,{1,&v},1,r,n);
    check(point==FixedVector{1024,0,std::numeric_limits<GameValue>::min()},"zero aspect reaches invalid CVTT rather than fallback");
    v=orthographic();
    point={1536,1536,std::numeric_limits<GameValue>::max()};
    unproject_screen(point,cache,{2,&v},1,r,n);
    check(point[0]==std::numeric_limits<GameValue>::min(),"depth plus one exceeds signed32 CVTT domain");
    n.conversion_sse2=false;
    point={1536,1536,std::numeric_limits<GameValue>::max()};
    unproject_screen(point,cache,{2,nullptr},1,r,n);
    check(point[0]==-2147482624,"legacy signed64 low32 wraps instead of SSE2 invalid");
    const auto saved_identity=cache.cached_view_identity;
    point={1,2,3};
    check(unproject_screen(point,cache,{0,nullptr},0,r,n)==ScreenPrepareResult::invalid_view,"null native boundary");
    check(point==FixedVector{1,2,3} && cache.cached_view_identity==saved_identity,"invalid view preserves input and cache");
    check(prepare_screen(cache,{3,nullptr},r,n)==ScreenPrepareResult::invalid_view,"missing fields on miss rejected");
    v=orthographic(); v.flags=0; v.size_x=0; v.size_y=0;
    auto zero_render=render(); zero_render.video_width=0; zero_render.video_height=0;
    n.crt_sse2=false; n.crt_handler_bypass=true;
    errno=19;
    prepare_screen(cache,{4,&v},zero_render,n);
    check(errno==19,"original fallback bypass leaves errno untouched for NaN atan");
    n.crt_handler_bypass=false;
    prepare_screen(cache,{5,&v},zero_render,n);
    check(errno==0x21,"original non-bypass NaN fallback takes default errno path");
}
void ambient_rounding() {
    const Environment environment;
    const auto r=render();
    ScreenNumericRuntime n;
    n.conversion_sse2=false;
    auto v=orthographic();
    v.position[0]=std::numeric_limits<GameValue>::max();
    for (std::uint16_t rc=0;rc<4;++rc) {
        const auto cw=std::uint16_t(0x027f|(rc<<10));
        const auto mxcsr=std::uint32_t(0x1f80|(std::uint32_t(rc)<<13));
        asm volatile("fnclex; fldcw %0; ldmxcsr %1" : : "m"(cw),"m"(mxcsr));
        ScreenCache cache;
        FixedVector point{1536,1536,std::numeric_limits<GameValue>::max()};
        unproject_screen(point,cache,{1,&v},1,r,n);
        const bool upper=rc==0 || rc==2;
        check(std::bit_cast<std::uint32_t>(cache.view.position[0])==
              (upper ? 0x4a000000u : 0x49ffffffu),"FILD then binary32 store follows ambient RC");
        check(point[0]==(upper ? -2147482624 : -2147482880),
              "depth storage before plus one and legacy low32 under four RC modes");
    }
}
}
int main() {
    try {
        const Environment environment;
        projection_and_depth(); identity_and_viewport(); conversion_boundaries();
        ambient_rounding();
        std::cout << "original screen instruction boundaries passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
