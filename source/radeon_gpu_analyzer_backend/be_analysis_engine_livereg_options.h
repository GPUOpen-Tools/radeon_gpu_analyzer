//=============================================================================
/// Copyright (c) 2026 Advanced Micro Devices, Inc. All rights reserved.
/// @author AMD Developer Tools Team
/// @file
/// @brief Composition of the analysis engine's "analyse-liveness" command line options.
//=============================================================================

#ifndef RGA_RADEONGPUANALYZERBACKEND_SRC_BE_ANALYSIS_ENGINE_LIVEREG_OPTIONS_H_
#define RGA_RADEONGPUANALYZERBACKEND_SRC_BE_ANALYSIS_ENGINE_LIVEREG_OPTIONS_H_

// C++.
#include <cassert>
#include <sstream>
#include <string>

// Local.
#include "radeon_gpu_analyzer_backend/be_data_types.h"

namespace beKA
{
    // The analysis engine's live register analysis command and its options.
    static const char* kAnalysisEngineOptLivereg       = "analyse-liveness --arch-info";
    static const char* kAnalysisEngineOptLiveregSgpr   = "--reg-type sgpr";
    static const char* kAnalysisEngineOptLiveregAgpr   = "--reg-type agpr";
    static const char* kAnalysisEngineOptLiveregWave32 = "--wave-size 32";
    static const char* kAnalysisEngineOptLiveregWave64 = "--wave-size 64";

    // Returns the analysis engine's "--reg-type" option for the given register type,
    // or an empty string for vgpr, which is the analysis engine's default and
    // therefore needs no option.
    inline std::string GetAnalysisEngineLiveRegisterAnalysisRegTypeOption(beLiveRegAnalysisRegType reg_type)
    {
        std::string ret;
        switch (reg_type)
        {
        case kLiveRegTypeVgpr:
            // The analysis engine analyzes vgprs unless told otherwise.
            break;
        case kLiveRegTypeSgpr:
            ret = kAnalysisEngineOptLiveregSgpr;
            break;
        case kLiveRegTypeAgpr:
            ret = kAnalysisEngineOptLiveregAgpr;
            break;
        default:
            // We shouldn't get here.
            assert(false);
            break;
        }
        return ret;
    }

    // Returns the analysis engine's "--wave-size" option for the given wave size, or
    // an empty string for an unknown wave size, which lets it deduce the value from
    // the disassembly.
    inline std::string GetAnalysisEngineLiveRegisterAnalysisWaveSizeOption(beWaveSize wave_size)
    {
        std::string ret;
        switch (wave_size)
        {
        case kUnknownSize:
            // Let the analysis engine deduce the wave size from the disassembly.
            break;
        case kWave32:
            ret = kAnalysisEngineOptLiveregWave32;
            break;
        case kWave64:
            ret = kAnalysisEngineOptLiveregWave64;
            break;
        default:
            // We shouldn't get here.
            assert(false);
            break;
        }
        return ret;
    }

    // Composes the full analysis engine "analyse-liveness" option string for the
    // given register type and wave size.
    inline std::string ComposeAnalysisEngineLiveRegisterAnalysisOptions(beLiveRegAnalysisRegType reg_type, beWaveSize wave_size)
    {
        std::stringstream analysis_engine_option;
        analysis_engine_option << kAnalysisEngineOptLivereg;

        const std::string reg_type_option = GetAnalysisEngineLiveRegisterAnalysisRegTypeOption(reg_type);
        if (!reg_type_option.empty())
        {
            analysis_engine_option << " " << reg_type_option;
        }

        const std::string wave_size_option = GetAnalysisEngineLiveRegisterAnalysisWaveSizeOption(wave_size);
        if (!wave_size_option.empty())
        {
            analysis_engine_option << " " << wave_size_option;
        }

        return analysis_engine_option.str();
    }
}  // namespace beKA

#endif  // RGA_RADEONGPUANALYZERBACKEND_SRC_BE_ANALYSIS_ENGINE_LIVEREG_OPTIONS_H_
