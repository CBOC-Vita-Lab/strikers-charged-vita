// galaxyport18: vgx_copyguard.h on a hand-made buffer whose copyTex is empty (the replay36 shape: the command list copied, the sibling vectors not).
//   g++ -std=gnu++17 -fsanitize=address,undefined -I../src copy_guard.cpp -o /tmp/copy_guard && /tmp/copy_guard      (run_copy_guard_test.sh also builds mutants)
#include "vgx_copyguard.h"

#include <cstdio>

extern "C" int NpHostBlockFree(void*) { return 0; }

int main() {
    using namespace vgx;
    int failures = 0;
    auto check = [&](bool ok, const char* what) { if (!ok) { ++failures; std::printf("FAIL: %s\n", what); } };
    CmdBuf b;
    Cmd c{};
    c.type = CMD_COPY_TEX;
    c.arg = 0;
    b.cmds.push_back(c);                       // names copyTex[0] of an empty vector
    const CopyTexCmd& dead = copyguard::At(b, b.cmds[0].arg);
    check(dead.skip && !dead.texId && !dead.fromPass && !dead.srcTex && !dead.depth, "an empty copyTex reads a dead record");
    check(copyguard::Count() == 1, "the miss is counted once");
    CopyTexCmd real; real.texId = 7; real.dstW = 64; real.dstH = 32;
    b.copyTex.push_back(real);
    const CopyTexCmd& ok0 = copyguard::At(b, 0);
    check(&ok0 == &b.copyTex[0] && ok0.texId == 7, "a record in range is the record itself (no copy)");
    check(copyguard::Count() == 1, "an in-range read is not counted");
    const CopyTexCmd& edge = copyguard::At(b, 1);   // one past the end
    check(edge.skip && copyguard::Count() == 2, "index == size is out of range");
    check(copyguard::At(b, 0xFFFFFFFFu).skip && copyguard::Count() == 3, "a huge index is out of range");
    for (int i = 0; i < 10; ++i) (void)copyguard::At(b, 5);   // only the first lines are logged, all are counted
    check(copyguard::Count() == 13, "every miss counted");
    DrawRec draw{};
    Cmd sample{};
    sample.type = CMD_DRAW;
    b.cmds.push_back(sample);
    auto needed = [&] { return copyguard::NeedsStoredCopy(b, &draw, 0, 7); };
    draw.tex[7].texId = 7;
    draw.texMask = 0x80;
    check(!needed(), "a complete overwrite ends the old lifetime");
    b.copyTex[0].srcTex = 7;
    check(needed(), "read before write in an atlas copy");
    b.copyTex[0].skip = true;
    check(needed(), "a skipped overwrite does not hide the last sampler");
    draw.texMask = 0;
    check(!needed(), "an unused binding is not a read");
    b.copyTex[0].skip = false;
    b.copyTex[0].texId = 17;
    check(needed(), "a copy can itself be the first reader");
    b.copyTex[0].texId = 7;
    b.copyTex[0].srcTex = 0;
    b.copyTex[0].dstTexW = 64;
    check(needed(), "an atlas update cannot discard the rest of the texture");
    b.cmds[0].type = CMD_COPY_DISP;
    for (int unit = 0; unit < 8; ++unit) {
        for (int m = 0; m < 8; ++m) draw.tex[m].texId = m == unit ? 7 : 11;
        for (unsigned mask = 0; mask < 256; ++mask) {
            draw.texMask = static_cast<uint8_t>(mask);
            check(needed() == ((mask & (1u << unit)) != 0), "sparse sampler scan agrees with full scan");
        }
    }
    b.cmds[0].type = CMD_TEX_FREE;
    b.cmds[0].arg = 7;
    check(!needed(), "texture ID reuse after free is independent");
    std::printf("%s\n", failures ? "FAILED" : "copy_guard ok");
    return failures ? 1 : 0;
}
