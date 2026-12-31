#include "Renderer/MediaFormat.cpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

int main()
{
    for (unsigned depth : {8U, 10U, 12U, 16U})
    {
        MediaSideDataDOVIMetadata metadata{};
        metadata.Header.disable_residual_flag = 1U;
        metadata.Header.bl_bit_depth = static_cast<std::uint8_t>(depth);
        metadata.Header.coef_log2_denom = 20U;
        metadata.ColorMetadata.source_max_pq = 3079U;
        for (int i{0}; i < 3; ++i)
        {
            metadata.ColorMetadata.ycc_to_rgb_matrix[i * 3U + i] = 1U;
            metadata.ColorMetadata.rgb_to_lms_matrix[i * 3U + i] = 1U;
            auto& curve{metadata.Mapping.curves[i]};
            curve.num_pivots = 3;
            curve.pivots[1U] = static_cast<std::uint16_t>(1U << (depth - 1U));
            curve.pivots[2U] = static_cast<std::uint16_t>((1U << depth) - 1U);
            curve.poly_order[0] = curve.poly_order[1] = 1;
            curve.poly_coef[0][1] = curve.poly_coef[1][1] = 1 << 20;
        }
        VideoFrame frame;
        frame.format = PixelFormat::P010;
        Require(MapDovi(reinterpret_cast<const BYTE*>(&metadata), sizeof(metadata), true, frame), "DV mapping");
        for (auto& curve : frame.dovi->comp)
        {
            Require((curve.pivots[0] == 0) && (curve.pivots[1] == .5f), "ETSI pivot code units");
            Require(curve.pivots[2U] == static_cast<float>((1U << depth) - 1U) / static_cast<float>(1U << depth),
                    "maximum pivot below one");
            Require((curve.poly_coeffs[0][1] == 1) && (curve.poly_coeffs[1][1] == 1), "coefficient normalization");
        }
        Require(!frame.dovi->nlq_active, "single-layer metadata does not request missing FEL");
        metadata.Header.disable_residual_flag = 0U;
        Require(!MapDovi(reinterpret_cast<const BYTE*>(&metadata), sizeof(metadata), true, frame),
                "FEL remains rejected without decoded enhancement layer");
        metadata.Header.disable_residual_flag = 1U;
        metadata.Mapping.curves[0U].pivots[1U] = metadata.Mapping.curves[0U].pivots[2U];
        Require(!MapDovi(reinterpret_cast<const BYTE*>(&metadata), sizeof(metadata), true, frame),
                "invalid pivot ordering rejected");
    }
    std::puts("PASS Dolby Vision: 8/10/12/16-bit ETSI pivot units, coefficients, no false FEL enable, invalid input "
              "rejection");
}
