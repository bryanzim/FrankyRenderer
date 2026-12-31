#pragma once

// RPU parsing only. No HEVC pictures are decoded by this helper.

#include "Runtime.h"

#include <libdovi/rpu_parser.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

class DoviMetadataParser
{
    std::array<AVDOVIDataMapping, 16> mappings{};
    std::array<bool, 16> valid{};

    [[nodiscard]] static std::int64_t
    Fixed(const std::int64_t integer, const std::uint64_t fraction, const unsigned bits)
    {
        const std::int64_t scale{1LL << bits};
        check((fraction < static_cast<std::uint64_t>(scale)) && (integer >= INT64_MIN / scale) &&
                  (integer <= (INT64_MAX - static_cast<std::int64_t>(fraction)) / scale),
              "RPU fixed coefficient bounds");
        return integer * scale + static_cast<std::int64_t>(fraction);
    }

    template <typename T>
    [[nodiscard]] static const T& At(const T* const data, const std::size_t size, const std::size_t index)
    {
        check(data && (index < size), "RPU array bounds");
        return data[index];
    }

    static void Curve(AVDOVIReshapingCurve& out, const DoviReshapingCurve& in, const unsigned bits)
    {
        check((in.num_pivots_minus2 <= 7) && (in.pivots.len == in.num_pivots_minus2 + 2), "RPU pivot count");
        out.num_pivots = static_cast<std::uint8_t>(in.pivots.len);
        std::uint32_t pivot{0U};
        for (unsigned i{0U}; i < out.num_pivots; ++i)
        {
            // libdovi retains the bitstream's delta-coded pivot values.
            pivot += At(in.pivots.data, in.pivots.len, i);
            check(pivot <= UINT16_MAX, "RPU pivot bounds");
            out.pivots[i] = static_cast<std::uint16_t>(pivot);
        }
        for (unsigned i{0U}; i + 1U < out.num_pivots; ++i)
        {
            check(in.mapping_idc <= 1, "RPU mapping method");
            out.mapping_idc[i] = AVDOVIMappingMethod(in.mapping_idc);
            if (!in.mapping_idc)
            {
                check(in.polynomial, "RPU polynomial");
                const auto& poly{*in.polynomial};
                const auto order{At(poly.poly_order_minus1.data, poly.poly_order_minus1.len, i) + 1U};
                check((order <= 2U) && !At(poly.linear_interp_flag.data, poly.linear_interp_flag.len, i),
                      "RPU polynomial order/interpolation");
                out.poly_order[i] = static_cast<std::uint8_t>(order);
                const auto ip{At(poly.poly_coef_int.list, poly.poly_coef_int.len, i)};
                auto fp{At(poly.poly_coef.list, poly.poly_coef.len, i)};
                check(ip && fp, "RPU polynomial coefficient arrays");
                for (unsigned k{0U}; k <= order; ++k)
                {
                    out.poly_coef[i][k] = Fixed(At(ip->data, ip->len, k), At(fp->data, fp->len, k), bits);
                }
            }
            else
            {
                check(in.mmr, "RPU MMR");
                const auto& mmr{*in.mmr};
                const auto order{static_cast<unsigned>(At(mmr.mmr_order_minus1.data, mmr.mmr_order_minus1.len, i)) +
                                 1U};
                check(order <= 3, "RPU MMR order");
                out.mmr_order[i] = static_cast<std::uint8_t>(order);
                out.mmr_constant[i] = Fixed(At(mmr.mmr_constant_int.data, mmr.mmr_constant_int.len, i),
                                            At(mmr.mmr_constant.data, mmr.mmr_constant.len, i),
                                            bits);
                const auto ip{At(mmr.mmr_coef_int.list, mmr.mmr_coef_int.len, i)};
                auto fp{At(mmr.mmr_coef.list, mmr.mmr_coef.len, i)};
                check(ip && fp, "RPU MMR coefficient arrays");
                for (unsigned j{0U}; j < order; ++j)
                {
                    const auto integers{At(ip->list, ip->len, j)};
                    auto fractions{At(fp->list, fp->len, j)};
                    check(integers && fractions, "RPU MMR order arrays");
                    for (unsigned k{0U}; k < 7U; ++k)
                    {
                        out.mmr_coef[i][j][k] =
                            Fixed(At(integers->data, integers->len, k), At(fractions->data, fractions->len, k), bits);
                    }
                }
            }
        }
    }

  public:
    void Reset()
    {
        valid.fill(false);
    }

  private:
    using Rpu = std::unique_ptr<DoviRpuOpaque, decltype(&dovi_rpu_free)>;
    using Header = std::unique_ptr<const DoviRpuDataHeader, decltype(&dovi_rpu_free_header)>;

    [[nodiscard]] static Rpu Parse(const std::uint8_t* const nal, const std::size_t size)
    {
        Rpu rpu(dovi_parse_unspec62_nalu(nal, size), dovi_rpu_free);
        check(rpu && !dovi_rpu_get_error(rpu.get()), "valid RPU bitstream");
        return rpu;
    }

  public:
    // Null means genuine residual processing is required; keep the existing FEL decoder path.
    [[nodiscard]] AVFrame* ParseMel(const std::uint8_t* const nal, const std::size_t size)
    {
        const auto rpu{Parse(nal, size)};
        Header header(dovi_rpu_get_header(rpu.get()), dovi_rpu_free_header);
        check(header && (header->guessed_profile == 7) && header->el_type, "Profile 7 RPU header");
        if (std::strcmp(header->el_type, "MEL") != 0)
        {
            return nullptr;
        }
        return Convert(rpu.get(), *header);
    }

    // Profiles 5 and 8 carry a single layer; their RPU travels in the base-layer stream.
    // Profile 7 is converted as dovi_tool converts it to 8.1 (only asked for
    // behind a filter that changes the pictures): curves no-op, scene values kept.
    [[nodiscard]] AVFrame* ParseSingleLayer(const std::uint8_t* const nal, const std::size_t size)
    {
        const auto rpu{Parse(nal, size)};
        Header header(dovi_rpu_get_header(rpu.get()), dovi_rpu_free_header);
        if (header && (header->guessed_profile == 7))
        {
            check(dovi_convert_rpu_with_mode(rpu.get(), 2) == 0, "Profile 7 RPU conversion");
            header.reset(dovi_rpu_get_header(rpu.get()));
        }
        check(header && ((header->guessed_profile == 5) || (header->guessed_profile == 8)) &&
                  header->disable_residual_flag,
              "single-layer Profile 5/8 RPU header");
        return Convert(rpu.get(), *header);
    }

  private:
    [[nodiscard]] AVFrame* Convert(DoviRpuOpaque* const rpu, const DoviRpuDataHeader& headerData)
    {
        const auto* const header{&headerData};
        check((header->coefficient_data_type == 0) && (header->coefficient_log2_denom <= 32) &&
                  (header->bl_bit_depth_minus8 <= 8) && (header->el_bit_depth_minus8 <= 8) &&
                  (header->vdr_bit_depth_minus8 <= 8),
              "supported RPU coefficient representation");
        std::size_t bytes{0U};
        std::unique_ptr<AVDOVIMetadata, decltype(&av_free)> metadata(av_dovi_metadata_alloc(&bytes), av_free);
        check(metadata != nullptr, "RPU metadata allocation");
        const auto h{av_dovi_get_header(metadata.get())};
        h->rpu_type = header->rpu_type;
        h->rpu_format = header->rpu_format;
        h->vdr_rpu_profile = header->vdr_rpu_profile;
        h->vdr_rpu_level = header->vdr_rpu_level;
        h->chroma_resampling_explicit_filter_flag = header->chroma_resampling_explicit_filter_flag;
        h->coef_data_type = header->coefficient_data_type;
        h->coef_log2_denom = static_cast<std::uint8_t>(header->coefficient_log2_denom);
        h->vdr_rpu_normalized_idc = header->vdr_rpu_normalized_idc;
        h->bl_video_full_range_flag = header->bl_video_full_range_flag;
        h->bl_bit_depth = static_cast<std::uint8_t>(header->bl_bit_depth_minus8 + 8U);
        h->el_bit_depth = static_cast<std::uint8_t>(header->el_bit_depth_minus8 + 8U);
        h->vdr_bit_depth = static_cast<std::uint8_t>(header->vdr_bit_depth_minus8 + 8U);
        h->spatial_resampling_filter_flag = header->spatial_resampling_filter_flag;
        h->el_spatial_resampling_filter_flag = header->el_spatial_resampling_filter_flag;
        h->disable_residual_flag = header->disable_residual_flag;
        auto mapping{av_dovi_get_mapping(metadata.get())};
        if (header->use_prev_vdr_rpu_flag)
        {
            const std::size_t previous{static_cast<std::size_t>(header->prev_vdr_rpu_id)};
            check((header->prev_vdr_rpu_id < valid.size()) && valid[previous], "previous RPU mapping available");
            *mapping = mappings[previous];
        }
        else
        {
            std::unique_ptr<const DoviRpuDataMapping, decltype(&dovi_rpu_free_data_mapping)> data(
                dovi_rpu_get_data_mapping(rpu), dovi_rpu_free_data_mapping);
            check(data && (data->vdr_rpu_id < valid.size()), "RPU mapping id");
            mapping->vdr_rpu_id = static_cast<std::uint8_t>(data->vdr_rpu_id);
            mapping->mapping_color_space = static_cast<std::uint8_t>(data->mapping_color_space);
            mapping->mapping_chroma_format_idc = static_cast<std::uint8_t>(data->mapping_chroma_format_idc);
            mapping->num_x_partitions = static_cast<std::uint32_t>(data->num_x_partitions_minus1 + 1U);
            mapping->num_y_partitions = static_cast<std::uint32_t>(data->num_y_partitions_minus1 + 1U);
            mapping->nlq_method_idc = AVDOVINLQMethod(data->nlq_method_idc);
            for (int c{0}; c < 3; ++c)
            {
                Curve(mapping->curves[c], data->curves[c], h->coef_log2_denom);
                if (data->nlq)
                {
                    const auto& nlq{*data->nlq};
                    auto& out{mapping->nlq[c]};
                    out.nlq_offset = nlq.nlq_offset[c];
                    out.vdr_in_max =
                        Fixed(static_cast<std::int64_t>(nlq.vdr_in_max_int[c]), nlq.vdr_in_max[c], h->coef_log2_denom);
                    out.linear_deadzone_slope = Fixed(static_cast<std::int64_t>(nlq.linear_deadzone_slope_int[c]),
                                                      nlq.linear_deadzone_slope[c],
                                                      h->coef_log2_denom);
                    out.linear_deadzone_threshold =
                        Fixed(static_cast<std::int64_t>(nlq.linear_deadzone_threshold_int[c]),
                              nlq.linear_deadzone_threshold[c],
                              h->coef_log2_denom);
                }
            }
            mappings[mapping->vdr_rpu_id] = *mapping;
            valid[mapping->vdr_rpu_id] = true;
        }
        std::unique_ptr<const DoviVdrDmData, decltype(&dovi_rpu_free_vdr_dm_data)> dm(dovi_rpu_get_vdr_dm_data(rpu),
                                                                                      dovi_rpu_free_vdr_dm_data);
        check(dm && !dm->compressed && (dm->affected_dm_metadata_id == dm->current_dm_metadata_id),
              "complete uncompressed RPU color metadata");
        const auto color{av_dovi_get_color(metadata.get())};
        color->dm_metadata_id = static_cast<std::uint8_t>(dm->affected_dm_metadata_id);
        color->scene_refresh_flag = static_cast<std::uint8_t>(dm->scene_refresh_flag);
        const std::array<std::int16_t, 9U> ycc{dm->ycc_to_rgb_coef0,
                                               dm->ycc_to_rgb_coef1,
                                               dm->ycc_to_rgb_coef2,
                                               dm->ycc_to_rgb_coef3,
                                               dm->ycc_to_rgb_coef4,
                                               dm->ycc_to_rgb_coef5,
                                               dm->ycc_to_rgb_coef6,
                                               dm->ycc_to_rgb_coef7,
                                               dm->ycc_to_rgb_coef8};
        const std::array<std::int16_t, 9U> lms{dm->rgb_to_lms_coef0,
                                               dm->rgb_to_lms_coef1,
                                               dm->rgb_to_lms_coef2,
                                               dm->rgb_to_lms_coef3,
                                               dm->rgb_to_lms_coef4,
                                               dm->rgb_to_lms_coef5,
                                               dm->rgb_to_lms_coef6,
                                               dm->rgb_to_lms_coef7,
                                               dm->rgb_to_lms_coef8};
        for (int i{0}; i < 9; ++i)
        {
            color->ycc_to_rgb_matrix[i] = {ycc[i], 1U << 13U};
            color->rgb_to_lms_matrix[i] = {lms[i], 1U << 14U};
        }
        const std::array<std::uint32_t, 3U> offsets{
            dm->ycc_to_rgb_offset0, dm->ycc_to_rgb_offset1, dm->ycc_to_rgb_offset2};
        for (int i{0}; i < 3; ++i)
        {
            unsigned offset{offsets[i]}, denominator{1U << 28U};
            if (offset > INT_MAX)
            {
                offset >>= 1U;
                denominator >>= 1;
            }
            color->ycc_to_rgb_offset[i] = {static_cast<int>(offset), static_cast<int>(denominator)};
        }
        color->signal_eotf = dm->signal_eotf;
        color->signal_eotf_param0 = dm->signal_eotf_param0;
        color->signal_eotf_param1 = dm->signal_eotf_param1;
        color->signal_eotf_param2 = dm->signal_eotf_param2;
        color->signal_bit_depth = dm->signal_bit_depth;
        color->signal_color_space = dm->signal_color_space;
        color->signal_chroma_format = dm->signal_chroma_format;
        color->signal_full_range_flag = dm->signal_full_range_flag;
        color->source_min_pq = dm->source_min_pq;
        color->source_max_pq = dm->source_max_pq;
        color->source_diagonal = dm->source_diagonal;
        if (dm->dm_data.level1)
        {
            metadata->num_ext_blocks = 1;
            const auto block{av_dovi_get_ext(metadata.get(), 0)};
            block->level = 1;
            block->l1 = {dm->dm_data.level1->min_pq, dm->dm_data.level1->max_pq, dm->dm_data.level1->avg_pq};
        }
        std::unique_ptr<AVFrame, void (*)(AVFrame*)> frame(av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
        check(frame != nullptr, "RPU metadata carrier");
        const auto sd{av_frame_new_side_data(frame.get(), AV_FRAME_DATA_DOVI_METADATA, bytes)};
        check(sd != nullptr, "RPU frame metadata");
        std::memcpy(sd->data, metadata.get(), bytes);
        pl_dovi_metadata mapped{};
        pl_map_dovi_metadata(&mapped, metadata.get());
        check(!mapped.nlq_active, "metadata must not require residual processing");
        return frame.release();
    }
};
