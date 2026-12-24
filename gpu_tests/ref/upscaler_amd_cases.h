// The cases of ref/upscaler_amd.h, for out/fsr4 of gpu_tests/fsr4/make.sh.
#pragma once

using Set = std::function<void(int, S &, World &, Side &)>;
// As Choose, with the way that the version takes: Vulkan or DirectX 12.
Set Way(int upscaler, int preset, int output, int backend, float sharpness = 0.3f, bool sharpen = true) {
    return [=, all = Choose(upscaler, preset, output, sharpness, sharpen)](int f, S &v, World &w, Side &s) {
        all(f, v, w, s);
        if (f == 0) v.fsr411_backend = backend;
    };
}
// A letter for each frame's way: v Vulkan, d DirectX 12; a capital for 4.1.2.
Set Ways(int preset, int output, std::string ways, std::function<void(int)> more = {}) {
    return [=](int f, S &v, World &w, Side &s) {
        Choose(Fsr411, preset, output)(f, v, w, s);
        const char way = ways[std::min(u64(f), ways.size() - 1)];
        v.fsr411_backend = way == 'd' || way == 'D';
        v.upscaler = way < 'a' ? Fsr412 : Fsr411;
        if (more) more(f);
    };
}
enum { Vk_, Dx_ };
#define FAKE(text) {{"BB_FAKE_FSR", text}}

const std::vector<Case> amd_cases = {
    // The DLLs of SDK 2.4 stay once they are loaded: first where they cannot be.
    {"4.1.2 without its DLLs", "www", Way(Fsr412, 0, 1, Vk_), {{"BB_TEST_FSR24_DIR", "nowhere"}}},
    {"4.1.2 without its DLLs, DX12", "www", Way(Fsr412, 0, 1, Dx_), {{"BB_TEST_FSR24_DIR", "nowhere"}}},
    {"4.1.2, no DLLs", "www", Way(Fsr412, 0, 1, Vk_), {{"BB_TEST_FSR24_DIR", "broken"}}},
    {"4.1.2, no DLLs, DX12", "www", Way(Fsr412, 0, 1, Dx_), {{"BB_TEST_FSR24_DIR", "broken"}}},
    {"4.1.2, DLLs without the API", "www", Way(Fsr412, 0, 1, Vk_), {{"BB_TEST_FSR24_DIR", "./noapi"}}},
    {"4.1.2, DLLs without the API, DX12", "www", Way(Fsr412, 0, 1, Dx_), {{"BB_TEST_FSR24_DIR", "./noapi"}}},
    // The answer to the question whether 4.1.2 runs is kept for a folder: another name of it for each refusal.
    {"4.1.2 refuses to say its versions", "www", Way(Fsr412, 0, 1, Vk_), {{"BB_FAKE_FSR", "names1=3"}, {"BB_TEST_FSR24_DIR", "./fsr24"}}},
    {"4.1.2, versions the second time", "www", Way(Fsr412, 0, 1, Dx_), {{"BB_FAKE_FSR", "names2=3"}, {"BB_TEST_FSR24_DIR", "././fsr24"}}},
    {"4.1.2, no versions", "ww", Way(Fsr412, 0, 1, Dx_), {{"BB_FAKE_FSR", "count=0"}, {"BB_TEST_FSR24_DIR", "./././fsr24"}}},
    {"4.1.2, 65 versions", "ww", Way(Fsr412, 0, 1, Vk_), {{"BB_FAKE_FSR", "count=65"}, {"BB_TEST_FSR24_DIR", "././././fsr24"}}},
    {"4.1.2, more versions than said", "ww", Way(Fsr412, 0, 1, Vk_), {{"BB_FAKE_FSR", "more=1"}, {"BB_TEST_FSR24_DIR", "./././././fsr24"}}},
    {"4.1.2 is not among the versions", "ww", Way(Fsr412, 0, 1, Dx_), {{"BB_FAKE_FSR", "names=without"}, {"BB_TEST_FSR24_DIR", "././././././fsr24"}}},

    {"4.1.1 DX12", "wwwwwmww", Way(Fsr411, 0, 1, Dx_)},
    {"4.1.1 DX12, quality, 1440p", "mwwwmw", Way(Fsr411, 1, 2, Dx_, 1.4f)},
    {"4.1.1 DX12, performance, 4K, soft", "www", Way(Fsr411, 3, 3, Dx_, 0.3f, false)},
    {"4.1.1 DX12, through buffers", "wwwwmw", Way(Fsr411, 0, 1, Dx_), {{"BB_FSR411_SHARED_TEXTURES", "0"}}},
    {"4.1.1 DX12, through buffers, balanced, 1440p", "mwwwmw", Way(Fsr411, 2, 2, Dx_), {{"BB_FSR411_SHARED_TEXTURES", "0"}}},
    {"4.1.1 DX12, objects, debug", "www", Way(Fsr411, 1, 1, Dx_), {{"BB_FSR24_DEBUG", "1"}}, 1920, 1080, true},
    {"4.1.1 DX12, startup size", "mwwmw", Way(Fsr411, 1, 2, Dx_), Small, 1288, 720},
    {"4.1.1 DX12, frame generation", "wwmw", [](int f, S &v, World &w, Side &s) { Way(Fsr411, 1, 2, Dx_)(f, v, w, s); v.frame_gen = 1; }, {}, 1920, 1080, false, true},
    {"4.1.1 DX12, sizes", "wwwwwwww", [](int f, S &v, World &w, Side &s) {
        Way(Fsr411, 0, 1, Dx_)(f, v, w, s);
        v.preset = f / 2;
        v.output_res = f < 4 ? 1 : 2;
    }},
    {"4.1.1 DX12, no context", "www", Way(Fsr411, 0, 1, Dx_), FAKE("create=3")},
    {"4.1.1 DX12, no versions", "www", Way(Fsr411, 0, 1, Dx_), FAKE("names1=2")},
    {"4.1.1 DX12, versions the second time", "www", Way(Fsr411, 0, 1, Dx_), FAKE("names2=2")},
    {"4.1.1 DX12, too many versions", "www", Way(Fsr411, 0, 1, Dx_), FAKE("count=65")},
    {"4.1.1 DX12, not among the versions", "www", Way(Fsr411, 0, 1, Dx_), FAKE("names=without")},
    {"4.1.1 DX12, no answer which", "www", Way(Fsr411, 0, 1, Dx_), FAKE("version=5")},
    {"4.1.1 DX12, another", "www", Way(Fsr411, 0, 1, Dx_), FAKE("other=1")},
    {"4.1.1 DX12, one without a name", "www", Way(Fsr411, 0, 1, Dx_), FAKE("unnamed=1")},
    {"4.1.1 DX12, stops at the first", "www", Way(Fsr411, 0, 1, Dx_), FAKE("dispatch=4@1")},
    {"4.1.1 DX12, stops at the third", "wwwww", Way(Fsr411, 0, 1, Dx_), FAKE("dispatch=4@3")},
    {"4.1.1 DX12, its DLL is gone", "www", [](int f, S &v, World &w, Side &s) {
        Way(Fsr411, 0, 1, Dx_)(f, v, w, s);
        std::error_code e;
        if (f == 0) std::filesystem::rename("amd_fidelityfx_upscaler_dx12.dll", "gone.dll", e);
        if (f == 2) std::filesystem::rename("gone.dll", "amd_fidelityfx_upscaler_dx12.dll", e);
    }},
    {"4.1.1 DX12, no shared fences", "www", Way(Fsr411, 0, 1, Dx_), {}, 1920, 1080, false, false, "a"},
    {"4.1.1 DX12, not on this card", "www", Way(Fsr411, 0, 1, Dx_), {}, 1920, 1080, false, false, "n"},
    {"4.1.1 DX12, neither", "www", Way(Fsr411, 0, 1, Dx_), {}, 1920, 1080, false, false, "vn"},

    {"4.1.2", "wwwwwmww", Way(Fsr412, 0, 1, Vk_)},
    {"4.1.2, quality, 1440p", "mwwwmw", Way(Fsr412, 1, 2, Vk_, 1.4f)},
    {"4.1.2, performance, 4K, soft", "www", Way(Fsr412, 3, 3, Vk_, 0.3f, false)},
    {"4.1.2, debug, a message", "www", Way(Fsr412, 0, 1, Vk_), {{"BB_FSR24_DEBUG", "1"}, {"BB_FAKE_FSR", "message=1"}}},
    {"4.1.2, sizes", "wwwwwwww", [](int f, S &v, World &w, Side &s) {
        Way(Fsr412, 0, 1, Vk_)(f, v, w, s);
        v.preset = f / 2;
        v.output_res = f < 4 ? 1 : 2;
    }},
    {"4.1.2, no context", "www", Way(Fsr412, 0, 1, Vk_), FAKE("create=3")},
    {"4.1.2, nothing for a context", "www", Way(Fsr412, 0, 1, Vk_), FAKE("nothing=1")},
    {"4.1.2, no answer which", "www", Way(Fsr412, 0, 1, Vk_), FAKE("version=5")},
    {"4.1.2, another", "www", Way(Fsr412, 0, 1, Vk_), FAKE("other=1")},
    {"4.1.2, no memory told", "www", Way(Fsr412, 0, 1, Vk_), FAKE("memory=2")},
    {"4.1.2, stops at the third", "wwwww", Way(Fsr412, 0, 1, Vk_), FAKE("dispatch=4@3")},
    {"4.1.2, a device made without it", "www", Way(Fsr412, 0, 1, Vk_), {{"BB_TEST_FSR24_DIR", "fsr24/../fsr24"}}, 1920, 1080, false, false, "r"},
    {"4.1.2 on another card", "www", Way(Fsr412, 0, 1, Vk_), {{"BB_TEST_FSR24_DIR", "nowhere"}}, 1920, 1080, false, false, "x"},
    {"4.1.2 on another card, but known to run", "www", Way(Fsr412, 0, 1, Vk_), {{"BB_TEST_FSR24_DIR", "fsr24/."}}, 1920, 1080, false, false, "x"},
    {"4.1.2 DX12", "wwwwwmww", Way(Fsr412, 0, 1, Dx_)},
    {"4.1.2 DX12, quality, 1440p", "mwwwmw", Way(Fsr412, 1, 2, Dx_)},
    {"4.1.2 DX12, through buffers, debug, a message", "wwww", Way(Fsr412, 1, 1, Dx_), {{"BB_FSR411_SHARED_TEXTURES", "0"}, {"BB_FSR24_DEBUG", "1"}, {"BB_FAKE_FSR", "message=1"}}},
    {"4.1.2 DX12, no context", "www", Way(Fsr412, 0, 1, Dx_), FAKE("create=3")},
    {"4.1.2 DX12, another", "www", Way(Fsr412, 0, 1, Dx_), FAKE("other=1")},
    {"4.1.2 DX12, stops at the second", "wwww", Way(Fsr412, 0, 1, Dx_), FAKE("dispatch=4@2")},
    {"4.1.2 DX12, no memory told", "ww", Way(Fsr412, 0, 1, Dx_), FAKE("memory=2")},

    {"from way to way, 4.1.2", "wwwwwwmww", Ways(0, 1, "VVDDVVDDV")},
    {"from way to way, 4.1.2, 1440p", "wwwwmwww", Ways(1, 2, "DDVVDDVV")},
    {"from way to way, 4.1.1", "wwwwwwww", Ways(0, 1, "vvddvvdd")},
    {"from way to way, both", "wwwwwwwwww", Ways(1, 1, "vVdDvDVdvD")},
    {"to a way that fails, and back", "wwwwwwww", Ways(0, 1, "VVDDVVDD", [](int f) { _putenv_s("BB_FAKE_FSR", f == 2 ? "create=3" : ""); })},
    {"to Vulkan, which fails, and back", "wwwwwwww", Ways(0, 1, "DDVVDDVV", [](int f) { _putenv_s("BB_FAKE_FSR", f == 2 ? "dispatch=3" : ""); })},
    {"both ways fail", "wwwwwwww", Ways(0, 1, "VVDDVVDD", [](int f) { _putenv_s("BB_FAKE_FSR", f == 2 ? "create=3" : ""); if (f == 2) _putenv_s("BB_FAKE_FSR", "create=3,names1=3"); })},
    {"to a way that this card has not", "wwwwww", Ways(0, 1, "vvddvv"), {}, 1920, 1080, false, false, "n"},
    {"to Vulkan, which this card has not", "wwwwww", Ways(0, 1, "ddvvdd"), {}, 1920, 1080, false, false, "v"},

    {"replay", "wwwwwmwwwwwwwww", Way(Fsr411, 0, 1, Vk_), {{"BB_FSR411_DIR", "fsr4_411"}}, 1920, 1080, false, false, "v"},
    {"replay, quality, 1440p, very sharp", "mwwwmw", Way(Fsr411, 1, 2, Vk_, 1.6f), {}, 1920, 1080, false, false, "v"},
    {"replay, performance, 4K, soft", "www", Way(Fsr411, 3, 3, Vk_, 0.3f, false), {}, 1920, 1080, false, false, "v"},
    {"replay, ultra performance", "wwww", Way(Fsr411, 4, 1, Vk_), {}, 1920, 1080, true, false, "v"},
    {"replay, ultra performance, 4K", "www", Way(Fsr411, 4, 3, Vk_), {}, 1920, 1080, false, false, "v"},
    {"replay, sizes", "wwwwwwww", [](int f, S &v, World &w, Side &s) {
        Way(Fsr411, 0, 1, Vk_)(f, v, w, s);
        v.preset = f / 2 % 5;
        v.output_res = f < 4 ? 1 : f == 7 ? 3 : 2;
        v.sharpness = f == 3 ? 0.0f : 0.5f;
    }, {}, 1920, 1080, false, false, "v"},
    {"replay, timed", "www", Way(Fsr411, 0, 1, Vk_), {{"BB_FSR4_PROFILE", "1"}}, 1920, 1080, false, false, "v"},
    {"replay, no folder", "www", Way(Fsr411, 0, 1, Vk_), {{"BB_FSR411_DIR", "nowhere"}}, 1920, 1080, false, false, "v"},
    {"replay, a file is missing", "www", Way(Fsr411, 0, 1, Vk_), {{"BB_FSR411_DIR", "missing"}}, 1920, 1080, false, false, "v"},
    {"replay, too few weights", "www", Way(Fsr411, 0, 1, Vk_), {{"BB_FSR411_DIR", "cut"}}, 1920, 1080, false, false, "v"},
    {"replay, no shader", "www", Way(Fsr411, 0, 1, Vk_), {{"BB_FSR411_DIR", "no_spirv"}}, 1920, 1080, false, false, "v"},
    {"replay, a broken shader", "www", Way(Fsr411, 0, 1, Vk_), {{"BB_FSR411_DIR", "malformed"}}, 1920, 1080, false, false, "v"},
    {"replay, an unknown resource", "www", Way(Fsr411, 0, 1, Vk_), {{"BB_FSR411_DIR", "unknown"}}, 1920, 1080, false, false, "v"},

    // With AMD's own shaders and the fsr4vk of the package, where they are given.
    {"fsr4vk, many frames", std::string(14, 'w'), Way(Fsr411, 1, 2, Vk_)},
    {"fsr4vk, quality, 4K, on a card with the other last pass", "wwwmw", Way(Fsr411, 1, 3, Vk_), {}, 1920, 1080, false, false, "d"},
    {"fsr4vk, sizes", "wwwwwwwwww", [](int f, S &v, World &w, Side &s) {
        Way(Fsr411, 0, 1, Vk_)(f, v, w, s);
        v.preset = f / 2;
        v.output_res = f < 4 ? 1 : f < 8 ? 2 : 3;
    }},
    {"v07, many frames", std::string(14, 'w'), Way(Fsr4, 1, 2, Vk_)},
    {"v07, sizes", "wwwwwwwwww", [](int f, S &v, World &w, Side &s) {
        Way(Fsr4, 0, 1, Vk_)(f, v, w, s);
        v.preset = f / 2;
        v.output_res = f < 4 ? 1 : f < 8 ? 2 : 3;
    }},
    // Without opt/, its pass 11 writes beyond its tensor: no two pictures of it are alike.
    {"v07, as it came", "WWW", Way(Fsr4, 0, 1, Vk_), {{"BB_FSR4_OPT", "0"}}},
    {"v07, no folder", "www", Way(Fsr4, 0, 1, Vk_), {{"BB_FSR4_DIR", "nowhere"}}},
};
#undef FAKE
