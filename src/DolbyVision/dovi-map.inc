// LGPL-2.1+ libplacebo v7.387.0 utils/libav_internal.h; two nested struct pointer declarations adapted to C++ auto.
[[nodiscard]] static bool pl_avdovi_nlq_is_trivial(const AVDOVIRpuDataHeader* header, const AVDOVINLQParams* nlq)
{
    return (nlq->nlq_offset == 0) && (nlq->vdr_in_max == (1ULL << header->coef_log2_denom)) &&
           (nlq->linear_deadzone_slope == 0) && (nlq->linear_deadzone_threshold == 0);
}

[[nodiscard]] static bool pl_avdovi_mapping_nlq_is_trivial(const AVDOVIRpuDataHeader* header, const AVDOVIDataMapping* mapping)
{
    return (mapping->nlq_method_idc == AV_DOVI_NLQ_LINEAR_DZ) && pl_avdovi_nlq_is_trivial(header, &mapping->nlq[0]) &&
           pl_avdovi_nlq_is_trivial(header, &mapping->nlq[1]) && pl_avdovi_nlq_is_trivial(header, &mapping->nlq[2]);
}

inline void pl_map_dovi_metadata(struct pl_dovi_metadata* out, const AVDOVIMetadata* data)
{
    if (!data)
    {
        return;
    }

    const AVDOVIRpuDataHeader* header { av_dovi_get_header(data) };
    const AVDOVIDataMapping* mapping { av_dovi_get_mapping(data) };
    const AVDOVIColorMetadata* color { av_dovi_get_color(data) };

    for (int i { 0 }; i < 3; ++i)
    {
        out->nonlinear_offset[i] = static_cast<float>(av_q2d(color->ycc_to_rgb_offset[i]));
    }
    for (int i { 0 }; i < 9; ++i)
    {
        float* nonlinear { &out->nonlinear.m[0][0] };
        float* linear { &out->linear.m[0][0] };
        nonlinear[i] = static_cast<float>(av_q2d(color->ycc_to_rgb_matrix[i]));
        linear[i] = static_cast<float>(av_q2d(color->rgb_to_lms_matrix[i]));
    }
    for (int c { 0 }; c < 3; ++c)
    {
        const AVDOVIReshapingCurve* csrc { &mapping->curves[c] };
        auto* cdst { &out->comp[c] };
        cdst->num_pivots = csrc->num_pivots;
        for (int i { 0 }; i < csrc->num_pivots; ++i)
        {
            const float scale { 1.0f / (1 << header->bl_bit_depth) };
            cdst->pivots[i] = scale * csrc->pivots[i];
        }
        for (int i { 0 }; i < csrc->num_pivots - 1; ++i)
        {
            const float scale { 1.0f / (1 << header->coef_log2_denom) };
            cdst->method[i] = static_cast<uint8_t>(csrc->mapping_idc[i]);
            switch (csrc->mapping_idc[i])
            {
            case AV_DOVI_MAPPING_POLYNOMIAL:
                for (int k { 0 }; k < 3; ++k)
                {
                    cdst->poly_coeffs[i][k] = (k <= csrc->poly_order[i]) ? scale * csrc->poly_coef[i][k] : 0.0f;
                }
                break;
            case AV_DOVI_MAPPING_MMR:
                cdst->mmr_order[i] = csrc->mmr_order[i];
                cdst->mmr_constant[i] = scale * csrc->mmr_constant[i];
                for (int j { 0 }; j < csrc->mmr_order[i]; ++j)
                {
                    for (int k { 0 }; k < 7; ++k)
                    {
                        cdst->mmr_coeffs[i][j][k] = scale * csrc->mmr_coef[i][j][k];
                    }
                }
                break;
            }
        }
    }

    // NLQ parameters for FEL composition. Populated whenever the bitstream
    // carries non-trivial LINEAR_DZ NLQ (i.e. residuals exist). Consumers
    // that have not bound an enhancement layer must not look at these fields.
    out->nlq_active = !header->disable_residual_flag && (mapping->nlq_method_idc == AV_DOVI_NLQ_LINEAR_DZ) &&
                      !pl_avdovi_mapping_nlq_is_trivial(header, mapping);
    if (out->nlq_active)
    {
        const double coef_scale { 1.0 / (1ULL << header->coef_log2_denom) };
        for (int c { 0 }; c < 3; ++c)
        {
            const AVDOVINLQParams* src { &mapping->nlq[c] };
            auto* dst { &out->nlq[c] };
            dst->offset = src->nlq_offset;
            dst->deadzone_slope = static_cast<float>(coef_scale * src->linear_deadzone_slope);
            dst->deadzone_threshold = static_cast<float>(coef_scale * src->linear_deadzone_threshold);
            dst->hdr_in_max = static_cast<float>(coef_scale * src->vdr_in_max);
        }
    }
}

[[nodiscard]] inline constexpr bool pl_avdovi_metadata_supported([[maybe_unused]] const AVDOVIMetadata* metadata) noexcept
{
    return true;
}

inline void pl_map_avdovi_metadata(struct pl_color_space* color, struct pl_color_repr* repr, struct pl_dovi_metadata* dovi,
                                   const AVDOVIMetadata* metadata)
{
    if (!color || !repr || !dovi)
    {
        return;
    }

    const AVDOVIColorMetadata* dovi_color { av_dovi_get_color(metadata) };
    pl_map_dovi_metadata(dovi, metadata);

    repr->dovi = dovi;
    repr->sys = PL_COLOR_SYSTEM_DOLBYVISION;
    color->primaries = PL_COLOR_PRIM_BT_2020;
    color->transfer = PL_COLOR_TRC_PQ;
    color->hdr.min_luma = pl_hdr_rescale(PL_HDR_PQ, PL_HDR_NITS, dovi_color->source_min_pq / 4095.0f);
    color->hdr.max_luma = pl_hdr_rescale(PL_HDR_PQ, PL_HDR_NITS, dovi_color->source_max_pq / 4095.0f);

#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(59, 12, 100)
    if (const AVDOVIDmData* dovi_ext { av_dovi_find_level(metadata, 1) })
    {
        color->hdr.max_pq_y = dovi_ext->l1.max_pq / 4095.0f;
        color->hdr.avg_pq_y = dovi_ext->l1.avg_pq / 4095.0f;
    }
#endif
}
