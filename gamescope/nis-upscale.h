/* Self-contained NVIDIA Image Scaling (NIS) v1.0.3 GLSL ES 3.00 fragment port.
 *
 * Adapted from NVIDIA Image Scaling SDK v1.0.3 (NIS_Config.h / NIS_Scaler.h):
 *
 * The MIT License (MIT)
 * Copyright (c) 2022 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#ifndef SUNSHINE_NIS_UPSCALE_H
#define SUNSHINE_NIS_UPSCALE_H

#include <stddef.h>
#include <stdio.h>

static float nis_clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

static void nis_fmt_float(char *dst, size_t dst_size, float v) {
    snprintf(dst, dst_size, "%.9f", (double)v);
    for (char *p = dst; *p; ++p) {
        if (*p == ',') *p = '.';
    }
}

static const char nis_glsl_tables[] =
"const float kNisScale[384] = float[384](\n"
"0.0000, 0.0000, 1.0000, 0.0000, 0.0000, 0.0000,\n"
"0.0029, -0.0127, 1.0000, 0.0132, -0.0034, 0.0000,\n"
"0.0063, -0.0249, 0.9985, 0.0269, -0.0068, 0.0000,\n"
"0.0088, -0.0361, 0.9956, 0.0415, -0.0103, 0.0005,\n"
"0.0117, -0.0474, 0.9932, 0.0562, -0.0142, 0.0005,\n"
"0.0142, -0.0576, 0.9897, 0.0713, -0.0181, 0.0005,\n"
"0.0166, -0.0674, 0.9844, 0.0874, -0.0220, 0.0010,\n"
"0.0186, -0.0762, 0.9785, 0.1040, -0.0264, 0.0015,\n"
"0.0205, -0.0850, 0.9727, 0.1206, -0.0308, 0.0020,\n"
"0.0225, -0.0928, 0.9648, 0.1382, -0.0352, 0.0024,\n"
"0.0239, -0.1006, 0.9575, 0.1558, -0.0396, 0.0029,\n"
"0.0254, -0.1074, 0.9487, 0.1738, -0.0439, 0.0034,\n"
"0.0264, -0.1138, 0.9390, 0.1929, -0.0488, 0.0044,\n"
"0.0278, -0.1191, 0.9282, 0.2119, -0.0537, 0.0049,\n"
"0.0288, -0.1245, 0.9170, 0.2310, -0.0581, 0.0059,\n"
"0.0293, -0.1294, 0.9058, 0.2510, -0.0630, 0.0063,\n"
"0.0303, -0.1333, 0.8926, 0.2710, -0.0679, 0.0073,\n"
"0.0308, -0.1367, 0.8789, 0.2915, -0.0728, 0.0083,\n"
"0.0308, -0.1401, 0.8657, 0.3120, -0.0776, 0.0093,\n"
"0.0313, -0.1426, 0.8506, 0.3330, -0.0825, 0.0103,\n"
"0.0313, -0.1445, 0.8354, 0.3540, -0.0874, 0.0112,\n"
"0.0313, -0.1460, 0.8193, 0.3755, -0.0923, 0.0122,\n"
"0.0313, -0.1470, 0.8022, 0.3965, -0.0967, 0.0137,\n"
"0.0308, -0.1479, 0.7856, 0.4185, -0.1016, 0.0146,\n"
"0.0303, -0.1479, 0.7681, 0.4399, -0.1060, 0.0156,\n"
"0.0298, -0.1479, 0.7505, 0.4614, -0.1104, 0.0166,\n"
"0.0293, -0.1470, 0.7314, 0.4829, -0.1147, 0.0181,\n"
"0.0288, -0.1460, 0.7119, 0.5049, -0.1187, 0.0190,\n"
"0.0278, -0.1445, 0.6929, 0.5264, -0.1226, 0.0200,\n"
"0.0273, -0.1431, 0.6724, 0.5479, -0.1260, 0.0215,\n"
"0.0264, -0.1411, 0.6528, 0.5693, -0.1299, 0.0225,\n"
"0.0254, -0.1387, 0.6323, 0.5903, -0.1328, 0.0234,\n"
"0.0244, -0.1357, 0.6113, 0.6113, -0.1357, 0.0244,\n"
"0.0234, -0.1328, 0.5903, 0.6323, -0.1387, 0.0254,\n"
"0.0225, -0.1299, 0.5693, 0.6528, -0.1411, 0.0264,\n"
"0.0215, -0.1260, 0.5479, 0.6724, -0.1431, 0.0273,\n"
"0.0200, -0.1226, 0.5264, 0.6929, -0.1445, 0.0278,\n"
"0.0190, -0.1187, 0.5049, 0.7119, -0.1460, 0.0288,\n"
"0.0181, -0.1147, 0.4829, 0.7314, -0.1470, 0.0293,\n"
"0.0166, -0.1104, 0.4614, 0.7505, -0.1479, 0.0298,\n"
"0.0156, -0.1060, 0.4399, 0.7681, -0.1479, 0.0303,\n"
"0.0146, -0.1016, 0.4185, 0.7856, -0.1479, 0.0308,\n"
"0.0137, -0.0967, 0.3965, 0.8022, -0.1470, 0.0313,\n"
"0.0122, -0.0923, 0.3755, 0.8193, -0.1460, 0.0313,\n"
"0.0112, -0.0874, 0.3540, 0.8354, -0.1445, 0.0313,\n"
"0.0103, -0.0825, 0.3330, 0.8506, -0.1426, 0.0313,\n"
"0.0093, -0.0776, 0.3120, 0.8657, -0.1401, 0.0308,\n"
"0.0083, -0.0728, 0.2915, 0.8789, -0.1367, 0.0308,\n"
"0.0073, -0.0679, 0.2710, 0.8926, -0.1333, 0.0303,\n"
"0.0063, -0.0630, 0.2510, 0.9058, -0.1294, 0.0293,\n"
"0.0059, -0.0581, 0.2310, 0.9170, -0.1245, 0.0288,\n"
"0.0049, -0.0537, 0.2119, 0.9282, -0.1191, 0.0278,\n"
"0.0044, -0.0488, 0.1929, 0.9390, -0.1138, 0.0264,\n"
"0.0034, -0.0439, 0.1738, 0.9487, -0.1074, 0.0254,\n"
"0.0029, -0.0396, 0.1558, 0.9575, -0.1006, 0.0239,\n"
"0.0024, -0.0352, 0.1382, 0.9648, -0.0928, 0.0225,\n"
"0.0020, -0.0308, 0.1206, 0.9727, -0.0850, 0.0205,\n"
"0.0015, -0.0264, 0.1040, 0.9785, -0.0762, 0.0186,\n"
"0.0010, -0.0220, 0.0874, 0.9844, -0.0674, 0.0166,\n"
"0.0005, -0.0181, 0.0713, 0.9897, -0.0576, 0.0142,\n"
"0.0005, -0.0142, 0.0562, 0.9932, -0.0474, 0.0117,\n"
"0.0005, -0.0103, 0.0415, 0.9956, -0.0361, 0.0088,\n"
"0.0000, -0.0068, 0.0269, 0.9985, -0.0249, 0.0063,\n"
"0.0000, -0.0034, 0.0132, 1.0000, -0.0127, 0.0029\n"
");\n"
"const float kNisUsm[384] = float[384](\n"
"0.0000, -0.6001, 1.2002, -0.6001, 0.0000, 0.0000,\n"
"0.0029, -0.6084, 1.1987, -0.5903, -0.0029, 0.0000,\n"
"0.0049, -0.6147, 1.1958, -0.5791, -0.0068, 0.0005,\n"
"0.0073, -0.6196, 1.1890, -0.5659, -0.0103, 0.0000,\n"
"0.0093, -0.6235, 1.1802, -0.5513, -0.0151, 0.0000,\n"
"0.0112, -0.6265, 1.1699, -0.5352, -0.0195, 0.0005,\n"
"0.0122, -0.6270, 1.1582, -0.5181, -0.0259, 0.0005,\n"
"0.0142, -0.6284, 1.1455, -0.5005, -0.0317, 0.0005,\n"
"0.0156, -0.6265, 1.1274, -0.4790, -0.0386, 0.0005,\n"
"0.0166, -0.6235, 1.1089, -0.4570, -0.0454, 0.0010,\n"
"0.0176, -0.6187, 1.0879, -0.4346, -0.0532, 0.0010,\n"
"0.0181, -0.6138, 1.0659, -0.4102, -0.0615, 0.0015,\n"
"0.0190, -0.6069, 1.0405, -0.3843, -0.0698, 0.0015,\n"
"0.0195, -0.6006, 1.0161, -0.3574, -0.0796, 0.0020,\n"
"0.0200, -0.5928, 0.9893, -0.3286, -0.0898, 0.0024,\n"
"0.0200, -0.5820, 0.9580, -0.2988, -0.1001, 0.0029,\n"
"0.0200, -0.5728, 0.9292, -0.2690, -0.1104, 0.0034,\n"
"0.0200, -0.5620, 0.8975, -0.2368, -0.1226, 0.0039,\n"
"0.0205, -0.5498, 0.8643, -0.2046, -0.1343, 0.0044,\n"
"0.0200, -0.5371, 0.8301, -0.1709, -0.1465, 0.0049,\n"
"0.0195, -0.5239, 0.7944, -0.1367, -0.1587, 0.0054,\n"
"0.0195, -0.5107, 0.7598, -0.1021, -0.1724, 0.0059,\n"
"0.0190, -0.4966, 0.7231, -0.0649, -0.1865, 0.0063,\n"
"0.0186, -0.4819, 0.6846, -0.0288, -0.1997, 0.0068,\n"
"0.0186, -0.4668, 0.6460, 0.0093, -0.2144, 0.0073,\n"
"0.0176, -0.4507, 0.6055, 0.0479, -0.2290, 0.0083,\n"
"0.0171, -0.4370, 0.5693, 0.0859, -0.2446, 0.0088,\n"
"0.0161, -0.4199, 0.5283, 0.1255, -0.2598, 0.0098,\n"
"0.0161, -0.4048, 0.4883, 0.1655, -0.2754, 0.0103,\n"
"0.0151, -0.3887, 0.4497, 0.2041, -0.2910, 0.0107,\n"
"0.0142, -0.3711, 0.4072, 0.2446, -0.3066, 0.0117,\n"
"0.0137, -0.3555, 0.3672, 0.2852, -0.3228, 0.0122,\n"
"0.0132, -0.3394, 0.3262, 0.3262, -0.3394, 0.0132,\n"
"0.0122, -0.3228, 0.2852, 0.3672, -0.3555, 0.0137,\n"
"0.0117, -0.3066, 0.2446, 0.4072, -0.3711, 0.0142,\n"
"0.0107, -0.2910, 0.2041, 0.4497, -0.3887, 0.0151,\n"
"0.0103, -0.2754, 0.1655, 0.4883, -0.4048, 0.0161,\n"
"0.0098, -0.2598, 0.1255, 0.5283, -0.4199, 0.0161,\n"
"0.0088, -0.2446, 0.0859, 0.5693, -0.4370, 0.0171,\n"
"0.0083, -0.2290, 0.0479, 0.6055, -0.4507, 0.0176,\n"
"0.0073, -0.2144, 0.0093, 0.6460, -0.4668, 0.0186,\n"
"0.0068, -0.1997, -0.0288, 0.6846, -0.4819, 0.0186,\n"
"0.0063, -0.1865, -0.0649, 0.7231, -0.4966, 0.0190,\n"
"0.0059, -0.1724, -0.1021, 0.7598, -0.5107, 0.0195,\n"
"0.0054, -0.1587, -0.1367, 0.7944, -0.5239, 0.0195,\n"
"0.0049, -0.1465, -0.1709, 0.8301, -0.5371, 0.0200,\n"
"0.0044, -0.1343, -0.2046, 0.8643, -0.5498, 0.0205,\n"
"0.0039, -0.1226, -0.2368, 0.8975, -0.5620, 0.0200,\n"
"0.0034, -0.1104, -0.2690, 0.9292, -0.5728, 0.0200,\n"
"0.0029, -0.1001, -0.2988, 0.9580, -0.5820, 0.0200,\n"
"0.0024, -0.0898, -0.3286, 0.9893, -0.5928, 0.0200,\n"
"0.0020, -0.0796, -0.3574, 1.0161, -0.6006, 0.0195,\n"
"0.0015, -0.0698, -0.3843, 1.0405, -0.6069, 0.0190,\n"
"0.0015, -0.0615, -0.4102, 1.0659, -0.6138, 0.0181,\n"
"0.0010, -0.0532, -0.4346, 1.0879, -0.6187, 0.0176,\n"
"0.0010, -0.0454, -0.4570, 1.1089, -0.6235, 0.0166,\n"
"0.0005, -0.0386, -0.4790, 1.1274, -0.6265, 0.0156,\n"
"0.0005, -0.0317, -0.5005, 1.1455, -0.6284, 0.0142,\n"
"0.0005, -0.0259, -0.5181, 1.1582, -0.6270, 0.0122,\n"
"0.0005, -0.0195, -0.5352, 1.1699, -0.6265, 0.0112,\n"
"0.0000, -0.0151, -0.5513, 1.1802, -0.6235, 0.0093,\n"
"0.0000, -0.0103, -0.5659, 1.1890, -0.6196, 0.0073,\n"
"0.0005, -0.0068, -0.5791, 1.1958, -0.6147, 0.0049,\n"
"0.0000, -0.0029, -0.5903, 1.1987, -0.6084, 0.0029\n"
");\n";

static const char nis_glsl_body[] =
"float nis_get_y(vec3 rgb) {\n"
"    return dot(vec3(0.2126, 0.7152, 0.0722), rgb);\n"
"}\n"
"float nis_calc_lti(float p0, float p1, float p2, float p3, float p4, float p5, int phase_index) {\n"
"    bool selector = (phase_index <= 32);\n"
"    float sel = selector ? p0 : p3;\n"
"    float a_min = min(min(p1, p2), sel);\n"
"    float a_max = max(max(p1, p2), sel);\n"
"    sel = selector ? p2 : p5;\n"
"    float b_min = min(min(p3, p4), sel);\n"
"    float b_max = max(max(p3, p4), sel);\n"
"    float a_cont = a_max - a_min;\n"
"    float b_cont = b_max - b_min;\n"
"    float cont_ratio = max(a_cont, b_cont) / (min(a_cont, b_cont) + NIS_K_EPS);\n"
"    return (1.0 - clamp((cont_ratio - NIS_K_MIN_CONTRAST_RATIO) * NIS_K_RATIO_NORM, 0.0, 1.0)) * NIS_K_CONTRAST_BOOST;\n"
"}\n"
"float nis_eval_poly6(float p0, float p1, float p2, float p3, float p4, float p5, int phase_int) {\n"
"    int base = phase_int * 6;\n"
"    float y = kNisScale[base + 0] * p0 + kNisScale[base + 1] * p1 + kNisScale[base + 2] * p2 +\n"
"              kNisScale[base + 3] * p3 + kNisScale[base + 4] * p4 + kNisScale[base + 5] * p5;\n"
"    float y_usm = kNisUsm[base + 0] * p0 + kNisUsm[base + 1] * p1 + kNisUsm[base + 2] * p2 +\n"
"                  kNisUsm[base + 3] * p3 + kNisUsm[base + 4] * p4 + kNisUsm[base + 5] * p5;\n"
"    float y_scale = 1.0 - clamp((y - NIS_K_SHARP_START_Y) * NIS_K_SHARP_SCALE_Y, 0.0, 1.0);\n"
"    float y_sharpness = y_scale * NIS_K_SHARP_STRENGTH_SCALE + NIS_K_SHARP_STRENGTH_MIN;\n"
"    y_usm *= y_sharpness;\n"
"    float y_sharpness_limit = (y_scale * NIS_K_SHARP_LIMIT_SCALE + NIS_K_SHARP_LIMIT_MIN) * y;\n"
"    y_usm = min(y_sharpness_limit, max(-y_sharpness_limit, y_usm));\n"
"    y_usm *= nis_calc_lti(p0, p1, p2, p3, p4, p5, phase_int);\n"
"    return y + y_usm;\n"
"}\n"
"vec4 nis_edge_map(const float p[36], int r0, int c0) {\n"
"    float p00 = p[(r0 + 0) * 6 + (c0 + 0)];\n"
"    float p01 = p[(r0 + 0) * 6 + (c0 + 1)];\n"
"    float p02 = p[(r0 + 0) * 6 + (c0 + 2)];\n"
"    float p10 = p[(r0 + 1) * 6 + (c0 + 0)];\n"
"    float p12 = p[(r0 + 1) * 6 + (c0 + 2)];\n"
"    float p20 = p[(r0 + 2) * 6 + (c0 + 0)];\n"
"    float p21 = p[(r0 + 2) * 6 + (c0 + 1)];\n"
"    float p22 = p[(r0 + 2) * 6 + (c0 + 2)];\n"
"    float g_0 = abs(p00 + p01 + p02 - p20 - p21 - p22);\n"
"    float g_45 = abs(p10 + p00 + p01 - p21 - p22 - p12);\n"
"    float g_90 = abs(p00 + p10 + p20 - p02 - p12 - p22);\n"
"    float g_135 = abs(p10 + p20 + p21 - p01 - p02 - p12);\n"
"    float g_0_90_max = max(g_0, g_90);\n"
"    float g_0_90_min = min(g_0, g_90);\n"
"    float g_45_135_max = max(g_45, g_135);\n"
"    float g_45_135_min = min(g_45, g_135);\n"
"    float denom = g_0_90_max + g_45_135_max;\n"
"    if (denom <= 0.0) {\n"
"        return vec4(0.0, 0.0, 0.0, 0.0);\n"
"    }\n"
"    float e_0_90 = min(g_0_90_max / denom, 1.0);\n"
"    float e_45_135 = 1.0 - e_0_90;\n"
"    bool c_0_90 = (g_0_90_max > (g_0_90_min * NIS_K_DETECT_RATIO)) && (g_0_90_max > NIS_K_DETECT_THRES) && (g_0_90_max > g_45_135_min);\n"
"    bool c_45_135 = (g_45_135_max > (g_45_135_min * NIS_K_DETECT_RATIO)) && (g_45_135_max > NIS_K_DETECT_THRES) && (g_45_135_max > g_0_90_min);\n"
"    bool c_g_0_90 = (g_0_90_max == g_0);\n"
"    bool c_g_45_135 = (g_45_135_max == g_45);\n"
"    float f_e_0_90 = (c_0_90 && c_45_135) ? e_0_90 : 1.0;\n"
"    float f_e_45_135 = (c_0_90 && c_45_135) ? e_45_135 : 1.0;\n"
"    float weight_0 = (c_0_90 && c_g_0_90) ? f_e_0_90 : 0.0;\n"
"    float weight_90 = (c_0_90 && !c_g_0_90) ? f_e_0_90 : 0.0;\n"
"    float weight_45 = (c_45_135 && c_g_45_135) ? f_e_45_135 : 0.0;\n"
"    float weight_135 = (c_45_135 && !c_g_45_135) ? f_e_45_135 : 0.0;\n"
"    return vec4(weight_0, weight_90, weight_45, weight_135);\n"
"}\n"
"float nis_filter_normal(const float p[36], int fx_int, int fy_int) {\n"
"    int bx = fx_int * 6;\n"
"    int by = fy_int * 6;\n"
"    float h_acc = 0.0;\n"
"    for (int j = 0; j < 6; ++j) {\n"
"        float v_acc = p[0 * 6 + j] * kNisScale[by + 0] +\n"
"                      p[1 * 6 + j] * kNisScale[by + 1] +\n"
"                      p[2 * 6 + j] * kNisScale[by + 2] +\n"
"                      p[3 * 6 + j] * kNisScale[by + 3] +\n"
"                      p[4 * 6 + j] * kNisScale[by + 4] +\n"
"                      p[5 * 6 + j] * kNisScale[by + 5];\n"
"        h_acc += v_acc * kNisScale[bx + j];\n"
"    }\n"
"    return h_acc;\n"
"}\n"
"float nis_add_dir_filters(const float p[36], float fx, float fy, int fx_int, int fy_int, vec4 w) {\n"
"    float f = 0.0;\n"
"    if (w.x > 0.0) {\n"
"        f += nis_eval_poly6(\n"
"            mix(p[0 * 6 + 2], p[0 * 6 + 3], fx),\n"
"            mix(p[1 * 6 + 2], p[1 * 6 + 3], fx),\n"
"            mix(p[2 * 6 + 2], p[2 * 6 + 3], fx),\n"
"            mix(p[3 * 6 + 2], p[3 * 6 + 3], fx),\n"
"            mix(p[4 * 6 + 2], p[4 * 6 + 3], fx),\n"
"            mix(p[5 * 6 + 2], p[5 * 6 + 3], fx),\n"
"            fy_int) * w.x;\n"
"    }\n"
"    if (w.y > 0.0) {\n"
"        f += nis_eval_poly6(\n"
"            mix(p[2 * 6 + 0], p[3 * 6 + 0], fy),\n"
"            mix(p[2 * 6 + 1], p[3 * 6 + 1], fy),\n"
"            mix(p[2 * 6 + 2], p[3 * 6 + 2], fy),\n"
"            mix(p[2 * 6 + 3], p[3 * 6 + 3], fy),\n"
"            mix(p[2 * 6 + 4], p[3 * 6 + 4], fy),\n"
"            mix(p[2 * 6 + 5], p[3 * 6 + 5], fy),\n"
"            fx_int) * w.y;\n"
"    }\n"
"    if (w.z > 0.0) {\n"
"        float pb45 = 0.5 + 0.5 * (fx - fy);\n"
"        float t1 = mix(p[2 * 6 + 1], p[1 * 6 + 2], pb45);\n"
"        float t3 = mix(p[3 * 6 + 2], p[2 * 6 + 3], pb45);\n"
"        float t5 = mix(p[4 * 6 + 3], p[3 * 6 + 4], pb45);\n"
"        pb45 -= 0.5;\n"
"        float ab45 = abs(pb45);\n"
"        float a = (pb45 >= 0.0) ? p[0 * 6 + 2] : p[2 * 6 + 0];\n"
"        float b = (pb45 >= 0.0) ? p[1 * 6 + 3] : p[3 * 6 + 1];\n"
"        float c = (pb45 >= 0.0) ? p[2 * 6 + 4] : p[4 * 6 + 2];\n"
"        float d = (pb45 >= 0.0) ? p[3 * 6 + 5] : p[5 * 6 + 3];\n"
"        float t0 = mix(p[1 * 6 + 1], a, ab45);\n"
"        float t2 = mix(p[2 * 6 + 2], b, ab45);\n"
"        float t4 = mix(p[3 * 6 + 3], c, ab45);\n"
"        float t6 = mix(p[4 * 6 + 4], d, ab45);\n"
"        float pp45 = fx + fy;\n"
"        if (pp45 >= 1.0) {\n"
"            pp45 -= 1.0;\n"
"            f += nis_eval_poly6(t1, t2, t3, t4, t5, t6, clamp(int(pp45 * 64.0), 0, 63)) * w.z;\n"
"        } else {\n"
"            f += nis_eval_poly6(t0, t1, t2, t3, t4, t5, clamp(int(pp45 * 64.0), 0, 63)) * w.z;\n"
"        }\n"
"    }\n"
"    if (w.w > 0.0) {\n"
"        float pb135 = 0.5 * (fx + fy);\n"
"        float t1 = mix(p[3 * 6 + 1], p[4 * 6 + 2], pb135);\n"
"        float t3 = mix(p[2 * 6 + 2], p[3 * 6 + 3], pb135);\n"
"        float t5 = mix(p[1 * 6 + 3], p[2 * 6 + 4], pb135);\n"
"        pb135 -= 0.5;\n"
"        float ab135 = abs(pb135);\n"
"        float a = (pb135 >= 0.0) ? p[5 * 6 + 2] : p[3 * 6 + 0];\n"
"        float b = (pb135 >= 0.0) ? p[4 * 6 + 3] : p[2 * 6 + 1];\n"
"        float c = (pb135 >= 0.0) ? p[3 * 6 + 4] : p[1 * 6 + 2];\n"
"        float d = (pb135 >= 0.0) ? p[2 * 6 + 5] : p[0 * 6 + 3];\n"
"        float t0 = mix(p[4 * 6 + 1], a, ab135);\n"
"        float t2 = mix(p[3 * 6 + 2], b, ab135);\n"
"        float t4 = mix(p[2 * 6 + 3], c, ab135);\n"
"        float t6 = mix(p[1 * 6 + 4], d, ab135);\n"
"        float pp135 = 1.0 + (fx - fy);\n"
"        if (pp135 >= 1.0) {\n"
"            pp135 -= 1.0;\n"
"            f += nis_eval_poly6(t1, t2, t3, t4, t5, t6, clamp(int(pp135 * 64.0), 0, 63)) * w.w;\n"
"        } else {\n"
"            f += nis_eval_poly6(t0, t1, t2, t3, t4, t5, clamp(int(pp135 * 64.0), 0, 63)) * w.w;\n"
"        }\n"
"    }\n"
"    return f;\n"
"}\n"
"vec4 sunshine_nis_sample_rgba(highp sampler2D img, highp vec2 uv) {\n"
"    ivec2 srcSizeI = textureSize(img, 0);\n"
"    vec2 srcSize = vec2(srcSizeI);\n"
"    float scaleX = abs(dFdx(uv.x)) * srcSize.x;\n"
"    float scaleY = abs(dFdy(uv.y)) * srcSize.y;\n"
"    vec4 base = textureLod(img, uv, 0.0);\n"
"    if (srcSizeI.x < 640 || srcSizeI.y < 360 || scaleX <= 0.0 || scaleY <= 0.0 || scaleX >= 0.99 || scaleY >= 0.99) {\n"
"        return base;\n"
"    }\n"
"    float srcX = uv.x * srcSize.x - 0.5;\n"
"    float srcY = uv.y * srcSize.y - 0.5;\n"
"    float bx = floor(srcX);\n"
"    float by = floor(srcY);\n"
"    int ix = int(bx);\n"
"    int iy = int(by);\n"
"    float fx = srcX - bx;\n"
"    float fy = srcY - by;\n"
"    int fx_int = clamp(int(fx * 64.0), 0, 63);\n"
"    int fy_int = clamp(int(fy * 64.0), 0, 63);\n"
"    float p[36];\n"
"    ivec2 maxCoord = srcSizeI - ivec2(1, 1);\n"
"    for (int r = 0; r < 6; ++r) {\n"
"        int sy = clamp(iy + r - 2, 0, maxCoord.y);\n"
"        for (int c = 0; c < 6; ++c) {\n"
"            int sx = clamp(ix + c - 2, 0, maxCoord.x);\n"
"            p[r * 6 + c] = nis_get_y(texelFetch(img, ivec2(sx, sy), 0).rgb);\n"
"        }\n"
"    }\n"
"    vec4 e00 = nis_edge_map(p, 1, 1);\n"
"    vec4 e01 = nis_edge_map(p, 1, 2);\n"
"    vec4 e10 = nis_edge_map(p, 2, 1);\n"
"    vec4 e11 = nis_edge_map(p, 2, 2);\n"
"    vec4 w = mix(mix(e00, e01, fx), mix(e10, e11, fx), fy);\n"
"    float baseWeight = 1.0 - w.x - w.y - w.z - w.w;\n"
"    float opY = nis_filter_normal(p, fx_int, fy_int) * baseWeight +\n"
"                nis_add_dir_filters(p, fx, fy, fx_int, fy_int, w);\n"
"    float corr = opY - nis_get_y(base.rgb);\n"
"    return vec4(clamp(base.rgb + vec3(corr), 0.0, 1.0), base.a);\n"
"}\n"
"vec3 sunshine_nis_sample(highp sampler2D img, highp vec2 uv) {\n"
"    return sunshine_nis_sample_rgba(img, uv).rgb;\n"
"}\n";

static int nis_format_glsl(float sharpness, char *buf, size_t buf_size) {
    sharpness = nis_clampf(sharpness, 0.0f, 1.0f);
    float slider = sharpness - 0.5f;
    float max_scale = (slider >= 0.0f) ? 1.25f : 1.75f;
    float min_scale = (slider >= 0.0f) ? 1.25f : 1.0f;
    float limit_scale = (slider >= 0.0f) ? 1.25f : 1.0f;

    float kDetectRatio = 2.0f * 1127.0f / 1024.0f;
    float kDetectThres = 64.0f / 1024.0f;
    float kMinContrastRatio = 2.0f;
    float kMaxContrastRatio = 10.0f;
    float kRatioNorm = 1.0f / (kMaxContrastRatio - kMinContrastRatio);
    float kContrastBoost = 1.0f;
    float kEps = 1.0f / 255.0f;

    float kSharpStartY = 0.45f;
    float kSharpEndY = 0.9f;
    float kSharpScaleY = 1.0f / (kSharpEndY - kSharpStartY);

    float kSharpStrengthMin = nis_clampf(0.4f + slider * min_scale * 1.2f, 0.0f, 100.0f);
    float kSharpStrengthMax = 1.6f + slider * max_scale * 1.8f;
    float kSharpStrengthScale = kSharpStrengthMax - kSharpStrengthMin;

    float kSharpLimitMin = nis_clampf(0.14f + slider * limit_scale * 0.32f, 0.1f, 100.0f);
    float kSharpLimitMax = 0.5f + slider * limit_scale * 0.6f;
    float kSharpLimitScale = kSharpLimitMax - kSharpLimitMin;

    char s_dr[32], s_dt[32], s_mcr[32], s_rn[32], s_cb[32], s_eps[32];
    char s_sy[32], s_scy[32], s_smin[32], s_ssc[32], s_lmin[32], s_lsc[32];
    nis_fmt_float(s_dr, sizeof(s_dr), kDetectRatio);
    nis_fmt_float(s_dt, sizeof(s_dt), kDetectThres);
    nis_fmt_float(s_mcr, sizeof(s_mcr), kMinContrastRatio);
    nis_fmt_float(s_rn, sizeof(s_rn), kRatioNorm);
    nis_fmt_float(s_cb, sizeof(s_cb), kContrastBoost);
    nis_fmt_float(s_eps, sizeof(s_eps), kEps);
    nis_fmt_float(s_sy, sizeof(s_sy), kSharpStartY);
    nis_fmt_float(s_scy, sizeof(s_scy), kSharpScaleY);
    nis_fmt_float(s_smin, sizeof(s_smin), kSharpStrengthMin);
    nis_fmt_float(s_ssc, sizeof(s_ssc), kSharpStrengthScale);
    nis_fmt_float(s_lmin, sizeof(s_lmin), kSharpLimitMin);
    nis_fmt_float(s_lsc, sizeof(s_lsc), kSharpLimitScale);

    int n = snprintf(buf, buf_size,
        "#define NIS_K_DETECT_RATIO %s\n"
        "#define NIS_K_DETECT_THRES %s\n"
        "#define NIS_K_MIN_CONTRAST_RATIO %s\n"
        "#define NIS_K_RATIO_NORM %s\n"
        "#define NIS_K_CONTRAST_BOOST %s\n"
        "#define NIS_K_EPS %s\n"
        "#define NIS_K_SHARP_START_Y %s\n"
        "#define NIS_K_SHARP_SCALE_Y %s\n"
        "#define NIS_K_SHARP_STRENGTH_MIN %s\n"
        "#define NIS_K_SHARP_STRENGTH_SCALE %s\n"
        "#define NIS_K_SHARP_LIMIT_MIN %s\n"
        "#define NIS_K_SHARP_LIMIT_SCALE %s\n"
        "%s%s",
        s_dr, s_dt, s_mcr, s_rn, s_cb, s_eps,
        s_sy, s_scy, s_smin, s_ssc, s_lmin, s_lsc,
        nis_glsl_tables, nis_glsl_body);
    return (n > 0 && (size_t)n < buf_size) ? n : -1;
}

#endif /* SUNSHINE_NIS_UPSCALE_H */
