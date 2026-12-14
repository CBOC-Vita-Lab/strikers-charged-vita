// Offline compact-TEV census. Emits hashes and counts only, never shader text.
#include "vgx_shadergen.h"
#include "vgx_tev_compact.h"
#define XXH_INLINE_ALL
#include <xxhash.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <vector>

using namespace vgx;
struct ListHeader { char magic[8]; uint32_t vsSize, fsSize, version, reserved; };
struct PackEntry { uint64_t hash; uint32_t kind, offset, size, reserved; };
using PackSet = std::set<std::pair<uint32_t, uint64_t>>;

static bool ReadPack(const std::string& path, PackSet& entries) {
    std::ifstream f(path, std::ios::binary);
    char magic[8]; uint32_t count, dataStart;
    if (!f.read(magic, 8) || !f.read(reinterpret_cast<char*>(&count), 4) || !f.read(reinterpret_cast<char*>(&dataStart), 4) ||
        std::memcmp(magic, "VGXPACK1", 8) != 0) return false;
    const std::streamoff tableEnd = 16 + static_cast<std::streamoff>(count) * sizeof(PackEntry);
    f.seekg(0, std::ios::end);
    const std::streamoff fileSize = f.tellg();
    if (tableEnd > fileSize || dataStart < tableEnd || static_cast<std::streamoff>(dataStart) > fileSize) return false;
    f.seekg(16, std::ios::beg);
    for (uint32_t i = 0; i < count; ++i) {
        PackEntry e{};
        if (!f.read(reinterpret_cast<char*>(&e), sizeof e) || e.kind > 1 || static_cast<std::streamoff>(e.offset) > fileSize ||
            static_cast<std::streamoff>(e.size) > fileSize - e.offset) return false;
        entries.emplace(e.kind, e.hash);
    }
    return true;
}

static bool OpenList(const std::string& path, std::FILE*& f) {
    f = std::fopen(path.c_str(), "rb");
    if (!f) { std::perror(path.c_str()); return false; }
    ListHeader h{};
    if (std::fread(&h, sizeof h, 1, f) != 1 || std::memcmp(h.magic, "VGXSHL01", 8) ||
        h.vsSize != sizeof(VsKey) || h.fsSize != sizeof(FsKey) || h.version != kShaderGenVersion) {
        std::fprintf(stderr, "incompatible shader list: %s\n", path.c_str()); std::fclose(f); f = nullptr; return false;
    }
    return true;
}

static bool Next(FILE* f, uint32_t& type, bool& truncated) {
    const int first = std::fgetc(f);
    if (first == EOF) {
        if (std::feof(f) && !std::ferror(f)) return false;
        std::fprintf(stderr,"error reading shader-list record type\n"); return false;
    }
    unsigned char bytes[4] = {static_cast<unsigned char>(first),0,0,0};
    if (std::fread(bytes + 1, 1, 3, f) != 3) { truncated = true; std::fprintf(stderr,"truncated shader-list record type\n"); return false; }
    std::memcpy(&type, bytes, 4);
    return true;
}

static uint64_t PackHash(const std::string& text) {
    const std::string full = "#version 100\n" + text;
    return XXH3_64bits(full.data(), full.size());
}

struct Stats { uint64_t total = 0, hits = 0, rewrites = 0; };
static bool Process(const std::string& path, const char* label, const PackSet& pack, FILE* csv, Stats& stats) {
    FILE* f = nullptr; if (!OpenList(path, f)) return false;
    uint32_t type; unsigned ordinal[2] = {};
    bool truncated = false;
    while (Next(f, type, truncated)) {
        if (type == 3 || type == 4 || type == 5) {
            uint32_t ignored[4]; const size_t n = type == 4 ? 4 : 2;
            if (std::fread(ignored, sizeof(uint32_t), n, f) != n) { std::fprintf(stderr,"truncated record in %s\n",path.c_str()); std::fclose(f); return false; }
            continue;
        }
        const bool fs = type == 2;
        if (type != 1 && !fs) { std::fprintf(stderr,"unknown record type %u in %s\n",type,path.c_str()); std::fclose(f); return false; }
        VsKey vk{}; FsKey fk{};
        const size_t keySize = fs ? sizeof fk : sizeof vk;
        if (std::fread(fs ? static_cast<void*>(&fk) : static_cast<void*>(&vk), 1, keySize, f) != keySize) {
            std::fprintf(stderr,"truncated key in %s\n",path.c_str()); std::fclose(f); return false;
        }
        const uint32_t kind = fs ? 1u : 0u;
        std::string original, live, compact;
        unsigned rows = 0, packedRows = 0; const char* status = "not-applicable";
        if (fs) {
            ShaderSource src0; src0.fragment = true; GenerateFragmentShader(fk, src0); original = src0.text;
            const FsKey liveKey = ShaderSwitchKey(fk);
            ShaderSource src; src.fragment = true; GenerateFragmentShader(liveKey, src); live = src.text; compact = live; rows = src.nTev; packedRows = rows;
            if (!src.zfVec && !(liveKey.prec & FSP_HALF)) {
                tevcompact::Layout layout{};
                if (tevcompact::Rewrite(live, src.nTev, layout, compact, src.tevInitMask)) { packedRows = layout.count; status = "rewritten"; ++stats.rewrites; }
                else status = "unchanged";
            } else status = "excluded-zfreeze-or-half";
        } else {
            ShaderSource src0; GenerateVertexShader(vk, src0); original = src0.text;
            const VsKey liveKey = ShaderSwitchKey(vk);
            ShaderSource src; GenerateVertexShader(liveKey, src); live = src.text;
            compact = live;
        }
        const uint64_t originalHash = PackHash(original), liveHash = PackHash(live), compactHash = PackHash(compact);
        const bool hit = pack.count({kind, originalHash}) != 0;
        ++stats.total; stats.hits += pack.count({kind, liveHash});
        std::fprintf(csv, "%s,%s,%u,%016llX,%016llX,%016llX,%u,%u,%s,%s,%s,%s\n", label, fs ? "fs" : "vs", ordinal[kind]++,
            (unsigned long long)originalHash, (unsigned long long)liveHash, (unsigned long long)compactHash, rows, packedRows,
            hit ? "yes" : "no", pack.count({kind, liveHash}) ? "yes" : "no", status, pack.count({kind, compactHash}) ? "yes" : "no");
    }
    const bool ok = !truncated && std::ferror(f) == 0;
    std::fclose(f);
    if (!ok) std::fprintf(stderr,"read error in %s\n",path.c_str());
    return ok;
}

static bool FindReferenceList(const std::string& seed, const std::string& packPath, std::string& out) {
    const std::vector<std::string> candidates = {seed + "/vgx_shaderlist.bin", packPath.substr(0, packPath.find_last_of('/')) + "/vgx_shaderlist.bin"};
    for (const auto& p : candidates) { std::ifstream f(p, std::ios::binary); if (f.good()) { out = p; return true; } }
    return false;
}

int main(int argc, char** argv) {
    if (argc != 4) { std::fprintf(stderr,"usage: %s <seed-dir> <pack> <out.csv>\n",argv[0]); return 2; }
    const std::string seed = argv[1], packPath = argv[2], outPath = argv[3];
    PackSet pack; if (!ReadPack(packPath, pack)) { std::fprintf(stderr,"invalid or truncated shader pack: %s\n",packPath.c_str()); return 2; }
    std::string refList; if (!FindReferenceList(seed, packPath, refList)) { std::fprintf(stderr,"vgx_shaderlist.bin not found in seed or pack directory\n"); return 2; }
    FILE* out = std::fopen(outPath.c_str(),"w"); if (!out) { std::perror(outPath.c_str()); return 2; }
    std::fprintf(out,"# ShaderSwitchKey flags: MSC_VGX_FS_HALF=%d MSC_VGX_TEX2D=%d MSC_VGX_FS_TRIM=%d MSC_VGX_TEV_CANON=%d MSC_VGX_FINCLAMP=%d\n",
        FsHalfMode(),Tex2dOn()?1:0,FsTrimOn()?1:0,TevCanonMode(),FinClampMode());
    std::fputs("# flags sourced from native/tools/seed/env_player.sh plus shader-affecting defaults in native/platform/vita/src/vita_plan.cpp\n"
               "# hash is XXH3-64 of #version 100\\n followed by generated GLSL; coverage uses live shader hashes\n"
               "catalogue,kind,ordinal,original_hash,live_hash,compact_hash,old_tev_rows,new_tev_rows,original_in_pack,live_in_pack,rewrite,compact_in_pack\n",out);
    Stats cat, ref;
    const std::string catalogue = seed + "/catalogue33-master.shl";
    const std::string core = seed + "/core33.shl";
    bool ok = Process(catalogue,"catalogue33-master",pack,out,cat);
    std::ifstream coreProbe(core, std::ios::binary); if (coreProbe.good()) { coreProbe.close(); ok = Process(core,"core33",pack,out,cat) && ok; }
    ok = Process(refList,"vgx_shaderlist",pack,out,ref) && ok;
    std::fclose(out);
    if (!ok) return 1;
    const double pct = cat.total ? 100.0 * cat.hits / cat.total : 0.0;
    std::printf("catalogue33-master/core33: %llu live hashes, %llu pack hits (%.2f%%), %llu candidate rewrites\n",
        (unsigned long long)cat.total,(unsigned long long)cat.hits,pct,(unsigned long long)cat.rewrites);
    std::printf("vgx_shaderlist.bin: %llu live hashes, %llu pack hits (%.2f%%) [%s]\n",
        (unsigned long long)ref.total,(unsigned long long)ref.hits,ref.total?100.0*ref.hits/ref.total:0.0,refList.c_str());
    return 0;
}
