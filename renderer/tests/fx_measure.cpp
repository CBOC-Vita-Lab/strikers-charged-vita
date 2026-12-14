#define main picture_half_test_main
#include "picture_half.cpp"
#undef main
#include <chrono>
extern "C" void* NpHostTryNew(size_t n) { return ::operator new(n); }
extern "C" void* NpHostBlockNew(size_t) { return nullptr; }
extern "C" int NpHostBlockFree(void*) { return 0; }

namespace {
using namespace vgx;
using namespace vgx::backend;

void Require(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL fx_measure: %s\n", what); std::exit(1); }
}
bool Same(const FxMeasure& a, const FxMeasure& b) {
    return a.px == b.px && a.bx0 == b.bx0 && a.by0 == b.by0 && a.bx1 == b.bx1 &&
        a.by1 == b.by1 && a.sumA == b.sumA && a.sumEdge == b.sumEdge &&
        a.tris == b.tris && a.behind == b.behind;
}
uint32_t rng = 0x715EEDu;
uint32_t Rand() { rng = rng * 1664525u + 1013904223u; return rng; }

void Build(CmdBuf& b, std::vector<DrawRec>& ds, ShaderSource& vs) {
    g_vsSrc[0] = &vs;
    b.uni.resize(40);
    for (unsigned i=0; i<16; ++i) b.uni[i] = (i%5 == 0) ? 1.0f : 0.0f;
    for (unsigned i=16; i<40; ++i) b.uni[i] = (i-16)%5 == 0 ? 1.0f : 0.0f;
    for (unsigned d=0; d<384; ++d) {
        const unsigned first = static_cast<unsigned>(b.vtx.size()/16);
        for (unsigned v=0; v<3; ++v) {
            float p[4];
            p[0] = static_cast<int>(Rand()%800)-400;
            p[1] = static_cast<int>(Rand()%600)-300;
            p[2] = 0;
            p[3] = 1;
            if ((d%97)==0) p[3] = -1; // behind / invalid projection
            auto* bytes = reinterpret_cast<const uint8_t*>(p);
            b.vtx.insert(b.vtx.end(), bytes, bytes+sizeof p);
            b.idx.push_back(static_cast<uint16_t>(first+v));
        }
        DrawRec r{};
        r.vsId=0; r.layoutMask=0; r.vtxCount=3; r.idxOffset=d*3; r.idxCount=3;
        r.ublock[UB_PROJ]=0; r.ublock[UB_MV]=16;
        r.rs.vpW=640; r.rs.vpH=448; r.rs.scW=640; r.rs.scH=448;
        ds.push_back(r);
    }
    ds[1].prim=PRIM_LINES;
    ds[2].ublock[UB_PROJ]=kNoBlock;
    ds[3].layoutMask=VL_SKIN;
}
}

int main() {
    using namespace vgx;
    using namespace vgx::backend;
    CmdBuf buf; std::vector<DrawRec> draws; ShaderSource vs{};
    vs.id=0; Build(buf, draws, vs);
    FxMeasurements cache; cache.Begin();
    for (unsigned id=0; id<draws.size(); ++id) {
        FxMeasure ref{}; uint32_t tris=0, behind=0; ShcExtra ex{}; ex.light=true;
        const double px=ShcPixels(buf, draws[id], &vs, tris, behind, ex, false);
        ref={px,ex.bx0,ex.by0,ex.bx1,ex.by1,ex.sumA,ex.sumEdge,tris,behind};
        Require(Same(ref, cache.Get(buf,draws.data(),id)), "all cached fields match baseline");
        const FxMeasure edgeRef = [&] { ShcExtra x{}; x.light=true; uint32_t t=0,h=0; double p=ShcPixels(buf,draws[id],&vs,t,h,x,true); return FxMeasure{p,x.bx0,x.by0,x.bx1,x.by1,x.sumA,x.sumEdge,t,h}; }();
        Require(Same(edgeRef, cache.Get(buf,draws.data(),id,true)), "edge upgrade matches baseline");
        Require(Same(edgeRef, cache.Get(buf,draws.data(),id)), "edge-upgraded entry serves weaker request");
    }
    const double oldPx = cache.Get(buf,draws.data(),10).px;
    float* moved = reinterpret_cast<float*>(buf.vtx.data()) + 10u*3u*4u;
    moved[0]=0; moved[1]=0; moved[4]=300; moved[5]=0; moved[8]=0; moved[9]=300;
    cache.Begin();
    ShcExtra changed{}; changed.light=true; uint32_t changedTris=0, changedBehind=0;
    const double changedPx=ShcPixels(buf,draws[10],&vs,changedTris,changedBehind,changed,false);
    Require(cache.Get(buf,draws.data(),10).px == changedPx && changedPx != oldPx, "Begin invalidates changed frame geometry");
    CmdBuf otherBuf; std::vector<DrawRec> otherDraws; ShaderSource otherVs{};
    Build(otherBuf,otherDraws,otherVs);
    FxMeasurements independent; independent.Begin();
    Require(independent.Get(otherBuf,otherDraws.data(),10).px != cache.Get(buf,draws.data(),10).px, "independent command buffers stay isolated");
    for (unsigned a=0; a<256; ++a) for (unsigned b=256; b<384; ++b) {
        FxMeasurements collision; collision.Begin();
        const auto& x=collision.Get(buf,draws.data(),a);
        const auto& y=collision.Get(buf,draws.data(),b);
        ShcExtra ex{}; ex.light=true; uint32_t t=0,h=0; double px=ShcPixels(buf,draws[b],&vs,t,h,ex,false);
        Require(Same(y,FxMeasure{px,ex.bx0,ex.by0,ex.bx1,ex.by1,ex.sumA,ex.sumEdge,t,h}), "256-slot collision replacement");
        (void)x;
    }
    // Alternate measurement order to avoid giving either implementation a warm-cache advantage.
    constexpr unsigned reads=4, rounds=9;
    volatile double sink=0;
    double baseNs[rounds]{}, cachedNs[rounds]{};
    for (unsigned round=0; round<rounds; ++round) {
        auto scanBase=[&] { auto start=std::chrono::steady_clock::now(); for (unsigned id=0;id<draws.size();++id) for(unsigned n=0;n<reads;++n) { ShcExtra x{}; x.light=true; uint32_t t=0,h=0; sink += ShcPixels(buf,draws[id],&vs,t,h,x,n==3); } return std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count(); };
        auto scanCached=[&] { FxMeasurements c; c.Begin(); auto start=std::chrono::steady_clock::now(); for (unsigned id=0;id<draws.size();++id) for(unsigned n=0;n<reads;++n) sink += c.Get(buf,draws.data(),id,n==3).px; return std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count(); };
        if (round&1) { cachedNs[round]=scanCached(); baseNs[round]=scanBase(); }
        else { baseNs[round]=scanBase(); cachedNs[round]=scanCached(); }
    }
    auto median=[](double* x) { std::sort(x,x+rounds); return x[rounds/2]; };
    const double b=median(baseNs), c=median(cachedNs);
    std::printf("fx_measure: %u draws, %u reads/draw, %u alternating rounds; baseline %.0f ns, cached %.0f ns, speedup %.2fx; sink %.0f\n", static_cast<unsigned>(draws.size()),reads,rounds,b,c,b/c,static_cast<double>(sink));
    return 0;
}
