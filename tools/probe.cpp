// Runs static discovery on a game executable. Unknown-build results are candidates only;
// this tool never writes to the game and never authorizes camera or walking writes.
#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "core/file_image.h"
#include "core/game_layout.h"
#include "core/locator.h"
#include "core/pe_image.h"

namespace {
struct GlobalUse {
  std::vector<fw::RipRef> refs;
  std::set<std::uint64_t> functions;
  unsigned loads = 0;
  unsigned stores = 0;
  unsigned addresses = 0;
};

void print_global_candidates(const fw::Memory& memory, const fw::PeImage& image) {
  const auto* text_section = image.section(".text");
  const auto* data_section = image.section(".data");
  const auto* pdata_section = image.section(".pdata");
  if (!text_section || !data_section || !pdata_section) {
    std::printf("global scan: missing .text, .data, or .pdata section\n");
    return;
  }
  const auto code = image.read_section(memory, *text_section);
  const auto data = image.read_section(memory, *data_section);
  const auto pdata = image.read_section(memory, *pdata_section);
  if (code.bytes.empty() || data.bytes.empty() || pdata.bytes.empty()) {
    std::printf("global scan: could not read required sections\n");
    return;
  }

  std::map<std::uint64_t, GlobalUse> uses;
  for (std::size_t i = 0; i + 7 <= code.bytes.size(); ++i) {
    const auto ref = fw::decode_rip_ref(code.bytes.data() + i, code.bytes.size() - i, code.address + i);
    if (!ref || !image.in_section(".data", ref->target)) continue;
    auto& use = uses[ref->target];
    use.refs.push_back(*ref);
    if (ref->opcode == 0x8B) ++use.loads;
    else if (ref->opcode == 0x89) ++use.stores;
    else if (ref->opcode == 0x8D) ++use.addresses;
    if (const auto start = fw::function_start(pdata, image.base(), ref->address)) use.functions.insert(*start);
  }

  std::vector<std::pair<std::uint64_t, GlobalUse>> ranked;
  ranked.reserve(uses.size());
  for (auto& item : uses) ranked.push_back(item);
  std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
    if (a.second.functions.size() != b.second.functions.size()) return a.second.functions.size() > b.second.functions.size();
    return a.second.refs.size() > b.second.refs.size();
  });

  std::printf("global scan: %zu .data targets referenced from .text; top candidates by distinct referencing functions\n", ranked.size());
  const std::size_t limit = std::min<std::size_t>(40, ranked.size());
  for (std::size_t i = 0; i < limit; ++i) {
    const auto& [address, use] = ranked[i];
    std::printf("  candidate #%02zu RVA +0x%llX refs=%zu functions=%zu loads=%u stores=%u lea=%u\n", i + 1,
                static_cast<unsigned long long>(address - image.base()), use.refs.size(), use.functions.size(),
                use.loads, use.stores, use.addresses);
    unsigned shown = 0;
    for (const auto function : use.functions) {
      if (shown++ == 8) break;
      std::printf("    function RVA +0x%llX\n", static_cast<unsigned long long>(function - image.base()));
    }
  }
  std::printf("global scan note: these are ranked static candidates, not verified scene addresses. Do not add them to kBuilds without disassembly and validation.\n");
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: freewalk_probe <eurotrucks2.exe>\n");
    return 2;
  }
  std::string error;
  const auto memory = fw::load_pe_file(argv[1], error);
  if (!memory) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return 1;
  }
  const auto image = fw::PeImage::parse(*memory, memory->base());
  if (!image) {
    std::fprintf(stderr, "the mapped image could not be parsed\n");
    return 1;
  }
  std::printf("timestamp 0x%08X, image size 0x%X, preferred base 0x%llX\n", image->timestamp(), image->image_size(),
              static_cast<unsigned long long>(image->preferred_base()));
  const auto* build = fw::layout::find_build(image->timestamp(), image->image_size());
  std::printf("verified build: %s\n", build ? build->name : "NO - check the layout again, then add the build to kBuilds in game_layout.h");
  for (const auto& s : image->sections())
    std::printf("  section %-8s rva 0x%08X size 0x%08X\n", s.name.c_str(), s.rva, s.virtual_size);

  std::vector<std::string> log;
  const auto manager = fw::find_camera_manager_global(*memory, *image, log);
  const auto free_camera = fw::find_type_vtable(*memory, *image, fw::layout::kFreeCameraClass, log);
  const auto developer = fw::find_cvar(*memory, *image, fw::layout::kDeveloperCvar, false, log);
  const auto speed = fw::find_cvar(*memory, *image, fw::layout::kFreeCameraSpeedCvar, false, log);
  const auto physx = fw::find_physx_scene_vtable(*memory, *image, log);
  for (const auto& line : log) std::printf("%s\n", line.c_str());

  std::printf("result: camera manager %s, free camera %s, g_developer %s, free camera speed %s, physx scene %s\n",
              manager ? "found" : "NOT FOUND", free_camera ? "found" : "NOT FOUND", developer ? "found" : "NOT FOUND",
              speed ? "found" : "NOT FOUND", physx ? "found" : "NOT FOUND");
  if (!build) print_global_candidates(*memory, *image);
  return manager && free_camera && developer && speed && physx ? 0 : 1;
}
