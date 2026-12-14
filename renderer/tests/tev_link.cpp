#define main picture_test_main
#include "picture_half.cpp"
#undef main

extern "C" int vgx_vita_has_packed_fragment(uint64_t) { return packPresent; }
extern "C" void* NpHostTryNew(size_t n) { return ::operator new(n); }
extern "C" void* NpHostBlockNew(size_t) { return nullptr; }
extern "C" int NpHostBlockFree(void*) { return 0; }

int main(int argc, char** argv) {
    using namespace vgx;
    using namespace vgx::backend;
    Check(argc == 2, "one mode per process");
    const std::string mode = argv[1];
    setenv("MSC_VGX_FS_REGS", mode == "off" ? "0" : mode == "bake" ? "2" : "1", 1);
    packPresent = mode != "absent";
    binaryAccepted = mode != "bad";
    failHalfLink = mode == "link";   // the mock fails a binary link, but accepts the normal text
    ShaderSource vs, fs;
    vs.text = "attribute vec4 a_pos; void main() { gl_Position = a_pos; }";
    fs.fragment = true;
    fs.nTev = 11;
    fs.text = "uniform vec4 u_tev[11];\nvoid main() { gl_FragColor = u_tev[10] * u_tev[3] + u_tev[8]; }";
    Check(CompileShaderSlot(vs, true) && CompileShaderSlot(fs, true), "both stages available");
    const Program& p = GetProgram(0, 0);
    Check(p.ok, "shader pair survived");
    const bool compact = mode == "bake" || mode == "packed";
    Check(p.nTev == (compact ? 3 : 11) && p.TevInputRows() == 11, "canonical inputs separate from shader rows");
    Check(p.tevLayout.count == (compact ? 3 : 0), "original link clears compact layout");
    Check(binaryLoads == (mode == "packed" || mode == "bad" || mode == "link" ? 1u : 0u), "binary attempts");
    Check(compiles == (mode == "packed" ? 1u : 2u), "no cold source compile for a packed candidate");
    if (compact) {
        float in[44], out[12];
        for (int i = 0; i < 44; ++i) in[i] = static_cast<float>(i);
        in[32] = in[33] = 230.0f;
        p.tevLayout.Pack(out, in, 3);
        Check(out[0] == 12 && out[4] == 230 && out[5] == 230 && out[11] == 43, "mapped alpha references");
    }
    tevcompact::Layout layout;
    std::string result;
    Check(!tevcompact::Rewrite("uniform vec4 u_tev[11]; u_tev[i]", 11, layout, result), "dynamic index refused");
    Check(!tevcompact::Rewrite("uniform vec4 u_tev[11]; u_tev[11]", 11, layout, result), "invalid literal refused");
    Program shadow;
    float palette[480] = {};
    shadow.shadow[kShOff[UB_LIGHT]] = 57;
    Check(BlockDiffers(shadow, UB_PAL, palette, 480, 0, 0), "oversized palette still uploads");
    Check(shadow.shadow[kShOff[UB_LIGHT]] == 57 && !shadow.shadowOk[UB_PAL], "no light-block corruption");
    std::printf("TEV compile/link + uniform check: %s passed\n", mode.c_str());
}
