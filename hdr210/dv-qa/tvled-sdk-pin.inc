// Optional LOCAL OFFSCREEN-only pins; never commit actual dependency manifests.
#include <array>
struct TvledSdkPin { const wchar_t* name; const char* hash; };
#ifdef TVLED_LOCAL_OFFSCREEN_PINS
#include "tvled-local-offscreen-pins.inc"
#else
static constexpr bool local_offscreen_pins=false;
static constexpr char offscreen_child_sha[]="";
static constexpr char offscreen_shader_sha[]="";
static constexpr char offscreen_fixture_sha[]="";
static constexpr char offscreen_libplacebo_sha[]="";
static constexpr std::array<TvledSdkPin,0> pinned_sdk_dlls{};
#endif
