// Offline GLES2 differential test for TEV uniform compaction.
#include "vgx_shadergen.h"
#include "vgx_tev_compact.h"

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace vgx;

struct ListHeader { char magic[8]; uint32_t vsSize, fsSize, version, reserved; };
static uint32_t rng = 0x9e3779b9u;
static uint32_t Rand() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static bool ReadExact(FILE* f, void* p, size_t n) { return std::fread(p, 1, n, f) == n; }

static GLuint Compile(GLenum type, const std::string& src, const char* label) {
    GLuint s = glCreateShader(type); const char* p = src.c_str(); GLint n = static_cast<GLint>(src.size());
    glShaderSource(s, 1, &p, &n); glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { GLint len = 0; glGetShaderiv(s, GL_INFO_LOG_LENGTH, &len); std::vector<char> log(std::max(1, len)); glGetShaderInfoLog(s, len, nullptr, log.data()); std::fprintf(stderr, "%s compile failed: %s\n", label, log.data()); glDeleteShader(s); return 0; }
    return s;
}

static std::string TestVertex(const std::string& fs) {
    std::string v = "attribute vec2 a_pos;\n";
    std::string body = "void main() { gl_Position=vec4(a_pos, 0.0, 1.0); vec2 uv = 0.5 * (a_pos + 1.0);\n";
    for (size_t p = 0; (p = fs.find("varying ", p)) != std::string::npos;) {
        const size_t e = fs.find(';', p);
        if (e == std::string::npos) return {};
        const std::string decl = fs.substr(p, e - p + 1);
        const size_t q = decl.find_last_of(" \t");
        const std::string name = decl.substr(q + 1, decl.size() - q - 2);
        v += decl + "\n";
        body += name + " = ";
        if (name == "v_col0") body += "vec4(uv, 0.23, uv.x);\n";
        else if (name == "v_col1") body += "vec4(uv.yx, 0.77, uv.y);\n";
        else if (name == "v_fz") body += "uv.y;\n";
        else if (name.rfind("v_tex", 0) == 0) body += decl.find("vec2") != std::string::npos ? "uv;\n" : "vec3(uv, 0.7);\n";
        else return {};
        p = e + 1;
    }
    return v + body + "}\n";
}
static GLuint Program(const std::string& fs, const char* label) {
    std::string vs = TestVertex(fs); GLuint a = Compile(GL_VERTEX_SHADER, vs, "synthetic vertex"), b = Compile(GL_FRAGMENT_SHADER, fs, label);
    if (!a || !b) { if(a)glDeleteShader(a); if(b)glDeleteShader(b); return 0; }
    GLuint p = glCreateProgram(); glAttachShader(p,a); glAttachShader(p,b); glBindAttribLocation(p,0,"a_pos"); glBindAttribLocation(p,1,"a_col"); glBindAttribLocation(p,2,"a_uv"); glLinkProgram(p);
    glDeleteShader(a); glDeleteShader(b); GLint ok=0; glGetProgramiv(p,GL_LINK_STATUS,&ok);
    if(!ok){ GLint len=0;glGetProgramiv(p,GL_INFO_LOG_LENGTH,&len);std::vector<char> log(std::max(1,len));glGetProgramInfoLog(p,len,nullptr,log.data());std::fprintf(stderr,"%s link failed: %s\n",label,log.data());glDeleteProgram(p);return 0;} return p;
}

using Pixels = std::array<uint8_t, 16 * 16 * 4>;
static void Render(GLuint p, const float* tev, unsigned rows, Pixels& pixels) {
    glUseProgram(p);
    GLint loc = glGetUniformLocation(p, "u_tev[0]");
    if (loc >= 0) glUniform4fv(loc, rows, tev);
    for (int m = 0; m < 8; ++m) {
        char name[24];
        std::snprintf(name, sizeof name, "u_tex%d", m);
        loc = glGetUniformLocation(p, name);
        if (loc >= 0) glUniform1i(loc, m);
    }
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    if (GLenum err = glGetError()) {
        std::fprintf(stderr, "GL failure for program %u: 0x%x\n", p, err);
        std::exit(2);
    }
}

static bool Init() {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr)) return false;
    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig cfg;
    EGLint count = 0;
    if (!eglChooseConfig(display, attrs, &cfg, 1, &count) || !count) return false;
    const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    const EGLint ca[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLSurface surf = eglCreatePbufferSurface(display, cfg, size);
    EGLContext ctx = eglCreateContext(display, cfg, EGL_NO_CONTEXT, ca);
    if (!eglMakeCurrent(display, surf, surf, ctx)) return false;
    std::printf("Renderer: %s\n", glGetString(GL_RENDERER));
    glViewport(0, 0, 16, 16);
    glClearColor(.13f, .29f, .47f, .61f);
    glDisable(GL_DITHER);
    // Oversized triangle covers every sample without a shared diagonal.
    const GLfloat verts[] = {-1, -1, 3, -1, -1, 3};
    GLuint vb;
    glGenBuffers(1, &vb);
    glBindBuffer(GL_ARRAY_BUFFER, vb);
    glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    GLuint textures[8];
    glGenTextures(8, textures);
    for (int m = 0; m < 8; ++m) {
        glActiveTexture(GL_TEXTURE0 + m);
        glBindTexture(GL_TEXTURE_2D, textures[m]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    return glGetError() == GL_NO_ERROR;
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    FILE* f = std::fopen(argv[1], "rb");
    if (!f) return 2;
    ListHeader h{};
    if (!ReadExact(f, &h, sizeof h) || std::memcmp(h.magic, "VGXSHL01", 8) ||
        h.vsSize != sizeof(VsKey) || h.fsSize != sizeof(FsKey) || h.version != kShaderGenVersion || !Init()) return 2;
    unsigned programs = 0, comparisons = 0, diffs = 0, controls = 0;
    for (;;) {
        uint32_t type;
        size_t got = std::fread(&type, 1, sizeof type, f);
        if (!got && std::feof(f)) break;
        if (got != sizeof type) return 2;
        if (type == 3 || type == 4 || type == 5) {
            uint32_t x[4];
            if (!ReadExact(f, x, type == 4 ? 16 : 8)) return 2;
            continue;
        }
        if (type == 1) {
            VsKey vk{};
            if (!ReadExact(f, &vk, sizeof vk)) return 2;
            continue;
        }
        FsKey k{};
        if (type != 2 || !ReadExact(f, &k, sizeof k)) return 2;
        const FsKey live = ShaderSwitchKey(k);
        ShaderSource src{};
        src.fragment = true;
        GenerateFragmentShader(live, src);
        if (src.zfVec || (live.prec & FSP_HALF)) continue;
        tevcompact::Layout layout{};
        std::string compact;
        if (!tevcompact::Rewrite(src.text, src.nTev, layout, compact, src.tevInitMask)) continue;
        GLuint po = Program(src.text, "original"), pc = Program(compact, "compact");
        if (!po || !pc || po == pc) return 1;
        ++programs;
        tevcompact::Layout actual;
        actual.SetMask(layout.Mask());
        if (layout.count != actual.count || std::memcmp(layout.row, actual.row, layout.count)) return 2;
        for (unsigned c = 0; c < 5; ++c) {
            rng = 0x1234567u + c * 971 + programs;
            for (int m = 0; m < 8; ++m) {
                glActiveTexture(GL_TEXTURE0 + m);
                std::array<uint8_t, 64> t;
                for (auto& b : t) b = Rand() >> 24;
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, t.data());
            }
            float tev[112], packed[112];
            for (float& x : tev) x = static_cast<float>(Rand() & 0xffffu) / 65535.f;
            // The two alpha references are byte values, not normalized floats.
            tev[32] = static_cast<float>(c * 63);
            tev[33] = 255.f - tev[32];
            actual.Pack(packed, tev, actual.count);
            Pixels a, b;
            Render(po, tev, src.nTev, a);
            Render(pc, packed, actual.count, b);
            for (size_t i = 0; i < a.size(); ++i) {
                ++comparisons;
                if (a[i] != b[i]) ++diffs;
            }
            if (!c) {
                std::fill_n(packed, 112, .123f);
                Render(pc, packed, actual.count, b);
                if (a != b) ++controls;
            }
        }
        glDeleteProgram(po);
        glDeleteProgram(pc);
    }
    std::fclose(f);
    std::printf("TEV oracle: %u programs, %u channels, %u differences; poisoned input caught by %u programs\n",
                programs, comparisons, diffs, controls);
    return (diffs || !programs || !controls) ? 1 : 0;
}
