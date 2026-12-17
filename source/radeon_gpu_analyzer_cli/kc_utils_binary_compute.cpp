//=============================================================================
/// Copyright (c) 2026 Advanced Micro Devices, Inc. All rights reserved.
/// @author AMD Developer Tools Team
/// @file
/// @brief Implementation for binary analysis compute strategy.
//=============================================================================

// C++.
#include <cassert>
#include <string>

// Shared.
#include "common/rga_cli_defs.h"
#include "common/rg_log.h"

// Backend.
#include "radeon_gpu_analyzer_backend/be_utils.h"
#include "radeon_gpu_analyzer_backend/be_isa_spec_metadata.h"
#include "radeon_gpu_analyzer_backend/be_opencl_definitions.h"
#include "radeon_gpu_analyzer_backend/be_program_builder_vulkan.h"

// Local.
#include "radeon_gpu_analyzer_cli/kc_cli_string_constants.h"
#include "radeon_gpu_analyzer_cli/kc_utils.h"
#include "radeon_gpu_analyzer_cli/kc_utils_binary_compute.h"
#include "radeon_gpu_analyzer_cli/kc_utils_lightning.h"
#include "radeon_gpu_analyzer_cli/kc_xml_writer.h"

static const char* kAmdgpuDisKernelName = "amdgpu_kernel_";

beKA::beStatus KcCliComputeBinaryAnalysisStrategy::WriteOutputFiles(const Config&                             config,
                                                                    const std::string&                        asic,
                                                                    const std::map<std::string, std::string>& kernel_to_disassembly,
                                                                    std::string&                              error_msg)
{
    beKA::beStatus     status                 = beKA::beStatus::kBeStatusGeneralFailed;
    const std::string& isa_file               = config.isa_file;
    size_t             long_kernel_name_count = 0;

    for (const auto& kernel : kernel_to_disassembly)
    {
        const auto& amdgpu_kernel_name         = kernel.first;
        const auto& shader_kernel_content      = kernel.second;
        std::string amdgpu_kernel_abbreviation = "";

        std::string amdgpu_out_file_name;
        KcUtils::ConstructOutputFileName(isa_file, "", kStrDefaultExtensionIsa, amdgpu_kernel_name, asic, amdgpu_out_file_name);
        bool isOk = !amdgpu_out_file_name.empty();
        if (isOk)
        {
            if (KcUtils::IsFileNameTooLong(amdgpu_out_file_name))
            {
                isOk = false;
                std::stringstream kss;
                kss << kAmdgpuDisKernelName << long_kernel_name_count;
                amdgpu_kernel_abbreviation = kss.str();
                KcUtils::ConstructOutputFileName(isa_file, "", kStrDefaultExtensionIsa, amdgpu_kernel_abbreviation, asic, amdgpu_out_file_name);
                long_kernel_name_count++;
                isOk = !amdgpu_out_file_name.empty();
            }
        }

        if (isOk)
        {
            KcUtils::DeleteFile(amdgpu_out_file_name);

            [[maybe_unused]] bool is_file_written = KcUtils::WriteTextFile(amdgpu_out_file_name, shader_kernel_content, nullptr);
            assert(is_file_written);
            if (!KcUtils::FileNotEmpty(amdgpu_out_file_name))
            {
                status = beKA::beStatus::kBeStatusWriteToFileFailed;
                std::stringstream error_stream;
                error_stream << amdgpu_kernel_name << ", output file name " << amdgpu_out_file_name;
                error_msg = error_stream.str();
            }
            else
            {
                // Store output metadata.
                StoreOutputFilesToOutputMD(config, asic, amdgpu_kernel_name, amdgpu_kernel_abbreviation, amdgpu_out_file_name);
                status = beKA::beStatus::kBeStatusSuccess;
            }
        }
    }
    return status;
}

void KcCliComputeBinaryAnalysisStrategy::StoreOutputFilesToOutputMD(const Config&      config,
                                                                    const std::string& asic,
                                                                    const std::string& kernel_name,
                                                                    const std::string& kernel_abbreviation,
                                                                    const std::string& isa_filename)
{
    RgOutputFiles outFiles                = RgOutputFiles(RgaEntryType::kOpenclKernel, isa_filename, binary_codeobj_file_);
    outFiles.input_file                   = kernel_name;
    outFiles.is_isa_file_temp             = config.isa_file.empty();
    outFiles.entry_abbreviation           = kernel_abbreviation;
    outFiles.wave_size                    = beWaveSize::kWave64;

    auto kernel_props_it = amdhsa_kernels_md_.props_map.find(kernel_name);
    if (kernel_props_it != amdhsa_kernels_md_.props_map.end())
    {
        outFiles.num_agprs_used = kernel_props_it->second.work_item_num_agprs;
    }

    output_metadata_[{asic, kernel_name}] = outFiles;
}

void KcCliComputeBinaryAnalysisStrategy::RunPostProcessingSteps(const Config& config)
{
    CmpilerPaths     compiler_paths   = {config.compiler_bin_path, config.compiler_inc_path, config.compiler_lib_path};
    bool             should_print_cmd = config.print_process_cmd_line;
    KcUtilsLightning util(binary_codeobj_file_, "", output_metadata_, should_print_cmd, log_callback_);
    util.RunPostProcessingSteps(config, compiler_paths);
}

bool KcCliComputeBinaryAnalysisStrategy::GenerateSessionMetadataFile(const Config& config)
{
    bool ret = !config.session_metadata_file.empty();
    assert(ret);

    if (ret && !output_metadata_.empty())
    {
        ret = KcXmlWriter::GenerateBinaryAnalysisSessionMetadataFile(config.session_metadata_file, binary_codeobj_file_, output_metadata_);
        if (!ret)
        {
            std::stringstream msg;
            msg << kStrErrorFailedToGenerateSessionMetdata << std::endl;
            log_callback_(msg.str());
        }
    }

    KcUtilsLightning::DeleteTempFiles(output_metadata_);

    return ret;
}

bool KcCliComputeBinaryAnalysisStrategy::GeneratCompilationSummary(const Config& config, const std::string& asic, RgaAnalysisSummary::AnalysisResult& result)
{
    bool ret = !config.session_summary_file.empty();
    if (ret && !output_metadata_.empty())
    {
        result.target_architecture_ = asic;

        if (config.include_target_metadata)
        {
            beKA::BeIsaSpecExplorer::PopulateFromSpec(asic, result.target_architecture_metadata_);
        }

        result.inputs_.inputs_.push_back(binary_codeobj_file_);
        result.output_.api_ = kStrRgaModeOpenclOffline;

        for (const auto& out_file_data : output_metadata_)
        {
            RgaAnalysisSummary::Kernel kernel;
            ret = ret && KcUtils::GenerateKernelSummary(
                             out_file_data.first.first, out_file_data.first.second, out_file_data.second, kernel, log_callback_, config.print_process_cmd_line);
            if (ret)
            {
                kernel.kernel_id_ = static_cast<int>(result.output_.kernels_.size());
                result.output_.kernels_.emplace_back(kernel);
            }
        }
    }
    return ret;
}
