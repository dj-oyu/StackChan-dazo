#pragma once

#include <cstddef>
#include <cstring>

namespace uhd_detect {
struct UhdAnchorSet {
    const float *anchors;
    const float *wh_scale;
    int count;
};

static inline constexpr float kAnchorsW32[] = {
    0.043749988f, 0.09443697f,
    0.14166658f, 0.3944257f,
    0.19374992f, 0.54062575f,
    0.25417292f, 0.63609403f,
    0.32081866f, 0.70833325f,
    0.41457725f, 0.76298106f,
    0.5312507f, 0.83333296f,
    0.73937494f, 0.9166665f,
};

static inline constexpr float kWhScaleW32[] = {
    1.4447073f, 1.2887398f,
    0.80199075f, 1.4255937f,
    0.96652293f, 1.2053999f,
    1.0346117f, 1.0612568f,
    1.0199301f, 1.1671503f,
    1.1353374f, 1.1796814f,
    1.2773969f, 1.1437598f,
    1.3112497f, 1.2324533f,
};

static inline constexpr float kAnchorsW14[] = {
    0.043750003f, 0.094436973f,
    0.14166667f, 0.39442584f,
    0.19375002f, 0.54062527f,
    0.25417307f, 0.63609391f,
    0.32081899f, 0.70833343f,
    0.41457781f, 0.76298094f,
    0.53124994f, 0.83333296f,
    0.73937541f, 0.91666591f,
};

static inline constexpr float kWhScaleW14[] = {
    1.2645912f, 1.6717758f,
    1.4080603f, 1.1772741f,
    0.91905361f, 1.2931548f,
    1.128221f, 1.3551321f,
    1.1886784f, 1.4098902f,
    1.3483253f, 1.3930144f,
    1.3456432f, 1.4402881f,
    1.2036384f, 1.3141366f,
};

static inline constexpr float kAnchorsAnc8W32Head[] = {
    2.7083000e-02f, 4.1668091e-02f,
    6.8121016e-02f, 1.0279302e-01f,
    8.7500028e-02f, 1.3055627e-01f,
    1.0625814e-01f, 1.5750004e-01f,
    1.3125019e-01f, 1.9166660e-01f,
    1.6458280e-01f, 2.3333186e-01f,
    2.1249996e-01f, 3.0000007e-01f,
    3.1042215e-01f, 4.3888870e-01f,
};

static inline constexpr float kWhScaleAnc8W32Head[] = {
    2.9691894e+00f, 1.2218597e+00f,
    1.0289718e+00f, 1.0665035e+00f,
    1.0475363e+00f, 1.1985750e+00f,
    1.3626738e+00f, 1.1803708e+00f,
    1.2696019e+00f, 1.3440658e+00f,
    1.1940233e+00f, 1.3933610e+00f,
    1.1819617e+00f, 1.3163528e+00f,
    9.6330529e-01f, 8.6391145e-01f,
};

static inline constexpr float kAnchorsW40[] = {
    2.1553853e-06f, 4.8937904e-06f,
    4.3483524e-06f, 7.8692810e-06f,
    5.0194476e-06f, 1.5980148e-05f,
    1.0523835e-05f, 1.4980503e-05f,
    9.8630517e-06f, 3.3532524e-05f,
    1.8394810e-05f, 5.0193834e-05f,
    3.2686890e-05f, 7.2109266e-05f,
    6.5764492e-05f, 8.7520377e-05f,
};

static inline constexpr float kWhScaleW40[] = {
    1.1052004f, 0.7689974f,
    1.1248873f, 1.1524976f,
    1.1474544f, 1.1747091f,
    1.1839403f, 1.1782105f,
    1.1877522f, 1.2349045f,
    0.9627373f, 1.1769345f,
    1.1073434f, 1.1735326f,
    13.743571f, 16.26899f,
};

static inline constexpr float kAnchorsAnc16W32[] = {
    3.02635658e-06f, 6.46879380e-06f, 6.32300817e-06f, 1.40926313e-05f,
    8.13052793e-06f, 1.96054280e-05f, 9.71134068e-06f, 2.68001568e-05f,
    1.17439813e-05f, 3.32903182e-05f, 1.40024895e-05f, 3.99599194e-05f,
    1.67134622e-05f, 4.57733149e-05f, 1.92088009e-05f, 5.26965669e-05f,
    2.19081558e-05f, 6.07231996e-05f, 2.55193081e-05f, 6.68508656e-05f,
    2.98108807e-05f, 7.16103677e-05f, 3.45543995e-05f, 7.66658413e-05f,
    4.14421411e-05f, 8.07022880e-05f, 4.99125345e-05f, 8.63856039e-05f,
    6.13213706e-05f, 9.16725039e-05f, 8.26347023e-05f, 9.93725262e-05f,
};

static inline constexpr float kWhScaleAnc16W32[] = {
    1.13001645e+00f, 1.17272377e+00f, 1.14395380e+00f, 1.17324901e+00f,
    1.19282222e+00f, 1.23107517e+00f, 1.13110387e+00f, 1.23999238e+00f,
    1.23372805e+00f, 1.20248353e+00f, 1.21209586e+00f, 1.20939171e+00f,
    1.07584357e+00f, 1.15044999e+00f, 1.13603473e+00f, 1.21550882e+00f,
    1.26873398e+00f, 1.18509626e+00f, 1.06293714e+00f, 1.28947246e+00f,
    1.13906920e+00f, 1.30407476e+00f, 1.27542281e+00f, 1.19643128e+00f,
    9.22454536e-01f, 1.31013215e+00f, 1.20553207e+00f, 1.37177920e+00f,
    1.14782047e+00f, 1.22924173e+00f, 1.34597931e+01f, 1.57487030e+01f,
};

// Width-mult 16 ("R" / fastest) variant. Upstream esp-who only ships W14/W32/W40
// anchor sets, so these values are transcribed from the model's bundled
// *_anchors.npy / *_wh_scale.npy (UHD release: ..._w16_..._nopost_nocat_espdl).
static inline constexpr float kAnchorsW16[] = {
    2.15476985e-06f, 4.89239892e-06f,
    4.34710182e-06f, 7.86704913e-06f,
    5.01802606e-06f, 1.59756000e-05f,
    1.05208610e-05f, 1.49761408e-05f,
    9.86025407e-06f, 3.35230943e-05f,
    1.83896045e-05f, 5.01796167e-05f,
    3.26776717e-05f, 7.20887183e-05f,
    6.57458077e-05f, 8.74954858e-05f,
};

static inline constexpr float kWhScaleW16[] = {
    0.913461864f, 0.913474619f,
    1.07822394f, 1.07823229f,
    1.07821703f, 1.07825756f,
    1.00954628f, 1.14432669f,
    1.14589250f, 1.12630069f,
    1.10297358f, 1.19820070f,
    0.996398032f, 1.02049923f,
    16.2250710f, 20.6098881f,
};

// Width-mult 32 ("res" family) variant — higher accuracy than w16 (mAP ~0.37 vs ~0.21).
// The esp-who header's kAnchorsW32 is the NON-"res" model's anchors and does NOT match the
// release ..._res_anc8_w32_... model, so (like w16) these are transcribed from that model's
// bundled *_anchors.npy / *_wh_scale.npy.
static inline constexpr float kAnchorsResW32[] = {
    2.153037713e-06f, 4.888462172e-06f,
    4.343542059e-06f, 7.860836376e-06f,
    5.013943337e-06f, 1.596288348e-05f,
    1.051237268e-05f, 1.496369532e-05f,
    9.852202311e-06f, 3.349627514e-05f,
    1.837489799e-05f, 5.013868576e-05f,
    3.265130363e-05f, 7.203000132e-05f,
    6.569362449e-05f, 8.742493810e-05f,
};

static inline constexpr float kWhScaleResW32[] = {
    1.003826857e+00f, 1.006924272e+00f,
    1.231159925e+00f, 1.270471931e+00f,
    1.235361814e+00f, 1.311156869e+00f,
    1.281433463e+00f, 1.295406938e+00f,
    1.100618362e+00f, 1.231957316e+00f,
    1.385549664e+00f, 1.432358265e+00f,
    1.078152657e+00f, 1.380432248e+00f,
    1.466682053e+01f, 1.798584938e+01f,
};

inline bool get_uhd_anchor_set(const char *model_name, UhdAnchorSet *out)
{
    if (!model_name || !out) {
        return false;
    }
    // Match the "res" release variants (per-model anchors) before the generic width checks,
    // whose kAnchorsW32/W14 are the older non-"res" anchor sets.
    if (std::strstr(model_name, "res_anc8_w32") != nullptr) {
        out->anchors = kAnchorsResW32;
        out->wh_scale = kWhScaleResW32;
        out->count = 8;
        return true;
    }
    if (std::strstr(model_name, "nopost_head") != nullptr) {
        out->anchors = kAnchorsAnc8W32Head;
        out->wh_scale = kWhScaleAnc8W32Head;
        out->count = 8;
        return true;
    }
    if (std::strstr(model_name, "w16") != nullptr) {
        out->anchors = kAnchorsW16;
        out->wh_scale = kWhScaleW16;
        out->count = 8;
        return true;
    }
    if (std::strstr(model_name, "anc16") != nullptr) {
        out->anchors = kAnchorsAnc16W32;
        out->wh_scale = kWhScaleAnc16W32;
        out->count = 16;
        return true;
    }
    if (std::strstr(model_name, "w40") != nullptr) {
        out->anchors = kAnchorsW40;
        out->wh_scale = kWhScaleW40;
        out->count = 8;
        return true;
    }
    if (std::strstr(model_name, "w14") != nullptr) {
        out->anchors = kAnchorsW14;
        out->wh_scale = kWhScaleW14;
        out->count = 8;
        return true;
    }
    if (std::strstr(model_name, "w32") != nullptr) {
        out->anchors = kAnchorsW32;
        out->wh_scale = kWhScaleW32;
        out->count = 8;
        return true;
    }
    return false;
}
} // namespace uhd_detect
