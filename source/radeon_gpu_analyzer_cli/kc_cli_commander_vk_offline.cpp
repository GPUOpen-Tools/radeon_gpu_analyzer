//=============================================================================
/// Copyright (c) 2020-2026 Advanced Micro Devices, Inc. All rights reserved.
/// @author AMD Developer Tools Team
/// @file
/// @brief Implementation for CLI Commander interface for compiling with the Vk-offline Compiler (amdllpc).
//=============================================================================

// C++.
#include <iterator>

// Local.
#include "radeon_gpu_analyzer_cli/kc_cli_commander_vk_offline.h"
#include "radeon_gpu_analyzer_cli/kc_cli_isa_spec_loader.h"
#include "radeon_gpu_analyzer_cli/kc_cli_string_constants.h"
#include "radeon_gpu_analyzer_cli/kc_utils.h"
#include "radeon_gpu_analyzer_cli/kc_statistics_parser_vulkan.h"
#include "radeon_gpu_analyzer_cli/kc_utils_vulkan.h"
#include "radeon_gpu_analyzer_cli/kc_xml_writer.h"

// Backend.
#include "radeon_gpu_analyzer_backend/be_analysis_summary.h"
#include "radeon_gpu_analyzer_backend/be_backend.h"
#include "radeon_gpu_analyzer_backend/be_isa_spec_metadata.h"
#include "radeon_gpu_analyzer_backend/be_metadata_parser.h"
#include "radeon_gpu_analyzer_backend/be_program_builder_binary.h"
#include "radeon_gpu_analyzer_backend/be_program_builder_vulkan.h"
#include "radeon_gpu_analyzer_backend/be_utils.h"

// Shared between CLI and GUI.
#include "common/rg_log.h"
#include "common/rga_version_info.h"
#include "common/rga_shared_utils.h"

// Infra.
#include "external/amdt_os_wrappers/Include/osFilePath.h"
#include "external/amdt_os_wrappers/Include/osDirectory.h"

// Constants: error messages.
static const char* kStrErrorVkOfflineCannotExtractVulkanVersion = "Error: unable to extract the Vulkan version.";
static const char* kStrErrorVkOfflineMixedInputFiles =
    "Error: cannot mix stage-specific input files (--vert, --tesc, --tese, --geom, --frag, --comp) with a stage-less SPIR-V input file.";


KcCLICommanderVkOffline::KcCLICommanderVkOffline()
    : vulkan_builder_(new BeProgramBuilderVkOffline)
{
}

KcCLICommanderVkOffline::~KcCLICommanderVkOffline()
{
    delete vulkan_builder_;
}

bool KcCLICommanderVkOffline::GetSupportedDevices()
{
    bool ret = !supported_devices_cache_.empty();
    if (!ret)
    {
        ret = BeProgramBuilderVkOffline::GetSupportedDevices(supported_devices_cache_);
    }
    return (ret && !supported_devices_cache_.empty());
}

void KcCLICommanderVkOffline::Version(Config& config, LoggingCallbackFunction callback)
{
    GT_UNREFERENCED_PARAMETER(config);

    std::stringstream log_msg;
    log_msg << kStrRgaProductName << " " << kStrRgaVersionPrefix << kStrRgaVersion << "." << kStrRgaBuildNum << std::endl;

    if (vulkan_builder_ != nullptr)
    {
        gtString vk_version;
        bool     rc = vulkan_builder_->GetVulkanVersion(vk_version);
        if (rc && !vk_version.isEmpty())
        {
            vk_version << L"\n";
            log_msg << vk_version.asASCIICharArray();
        }
        else
        {
            log_msg << kStrErrorVkOfflineCannotExtractVulkanVersion << std::endl;
        }
    }

    callback(log_msg.str());
}

bool IsIsaRequired(const Config& config)
{
    return (!config.isa_file.empty() || !config.livereg_analysis_file.empty() || !config.sgpr_livereg_analysis_file.empty() || !config.block_cfg_file.empty() ||
            !config.inst_cfg_file.empty() || !config.analysis_file.empty());
}

bool IsInputFileExtGlsl(const std::string& file_path)
{
    static const std::string kStrVulkanGlslFileExtension = "glsl";
    bool                     ret                         = false;

    // Get the file extension.
    size_t             offset = file_path.rfind('.');
    const std::string& ext    = (offset != std::string::npos && ++offset < file_path.size()) ? file_path.substr(offset) : "";
    if (ext == kStrVulkanGlslFileExtension)
    {
        ret = true;
    }
    return ret;
}

// Callback for printing to stdout.
static void LoggingCallback(const std::string& s)
{
    std::cout << s.c_str() << std::flush;
}

bool ValidateInputFiles(const Config& config, VkOfflineOptions& vulkan_options, bool& is_stageless_input_file_present, std::stringstream& log_msg)
{
    // Input validation.
    bool should_abort                      = false;
    bool is_vert_shader_present            = (!config.vertex_shader.empty());
    bool is_tess_control_shader_present    = (!config.tess_control_shader.empty());
    bool is_tess_evaluation_shader_present = (!config.tess_evaluation_shader.empty());
    bool is_geom_shader_present            = (!config.geometry_shader.empty());
    bool is_frag_shader_present            = (!config.fragment_shader.empty());
    bool is_comp_shader_present            = (!config.compute_shader.empty());
    bool is_mesh_shader_present            = (!config.mesh_shader.empty());
    bool is_task_shader_present            = (!config.task_shader.empty());
    bool is_pipe_input                     = (!config.pipe_file.empty());

    // Cannot mix compute and non-compute shaders in Vulkan.
    if (is_comp_shader_present && (is_vert_shader_present || is_tess_control_shader_present || is_tess_evaluation_shader_present || is_geom_shader_present ||
                                   is_frag_shader_present || is_mesh_shader_present || is_task_shader_present))
    {
        log_msg << kStrErrorGraphicsComputeMix << std::endl;
        should_abort = true;
    }

    // Cannot mix mesh shading with graphics shaders in Vulkan.
    if (!should_abort && (is_mesh_shader_present || is_task_shader_present) &&
        (is_vert_shader_present || is_tess_control_shader_present || is_tess_evaluation_shader_present || is_geom_shader_present))
    {
        log_msg << kStrErrorGraphicsMeshMix << std::endl;
        should_abort = true;
    }

    if (is_pipe_input)
    {
        if (KcUtils::GetFileExtension(config.pipe_file).compare("pipe") != 0)
        {
            const char* kStrErrorPipeFileExtension = "Error: .pipe file must have a .pipe extension.";
            std::cerr << kStrErrorPipeFileExtension << std::endl;
            should_abort = true;
        }
    }

    if (!should_abort && !config.input_files.empty() && !config.input_files[0].empty())
    {
        is_stageless_input_file_present     = true;
        should_abort                        = !KcUtils::ValidateShaderFileName("", config.input_files[0], log_msg);
        vulkan_options.stageless_input_file = config.input_files[0];
    }

    const std::string kTempFileName = "rga-temp-out";
    // Validate the input shaders.
    if (!should_abort && is_vert_shader_present)
    {
        should_abort = !KcUtils::ValidateShaderFileName(kStrVertexStage, config.vertex_shader, log_msg);
        if (IsInputFileExtGlsl(config.vertex_shader))
        {
            const auto& temp_vert_file = KcUtils::ConstructTempFileName(kTempFileName, kVulkanStageFileSuffix[BePipelineStage::kVertex]);
            should_abort               = !KcUtils::CopyTextFile(config.vertex_shader, temp_vert_file, LoggingCallback);
            vulkan_options.pipeline_shaders.vertex_shader << temp_vert_file.c_str();
        }
        else
        {
            vulkan_options.pipeline_shaders.vertex_shader << config.vertex_shader.c_str();
        }
    }

    if (!should_abort && is_tess_control_shader_present)
    {
        should_abort = !KcUtils::ValidateShaderFileName(kStrTessellationControlStageName, config.tess_control_shader, log_msg);
        if (IsInputFileExtGlsl(config.tess_control_shader))
        {
            const auto& temp_tesc_name = KcUtils::ConstructTempFileName(kTempFileName, kVulkanStageFileSuffix[BePipelineStage::kTessellationControl]);
            should_abort               = !KcUtils::CopyTextFile(config.tess_control_shader, temp_tesc_name, LoggingCallback);
            vulkan_options.pipeline_shaders.tessellation_control_shader << temp_tesc_name.c_str();
        }
        else
        {
            vulkan_options.pipeline_shaders.tessellation_control_shader << config.tess_control_shader.c_str();
        }
    }

    if (!should_abort && is_tess_evaluation_shader_present)
    {
        should_abort = !KcUtils::ValidateShaderFileName(kStrTessellationEvaluationStageName, config.tess_evaluation_shader, log_msg);
        if (IsInputFileExtGlsl(config.tess_evaluation_shader))
        {
            const auto& temp_tese_name = KcUtils::ConstructTempFileName(kTempFileName, kVulkanStageFileSuffix[BePipelineStage::kTessellationEvaluation]);
            should_abort               = !KcUtils::CopyTextFile(config.tess_evaluation_shader, temp_tese_name, LoggingCallback);
            vulkan_options.pipeline_shaders.tessellation_evaluation_shader << temp_tese_name.c_str();
        }
        else
        {
            vulkan_options.pipeline_shaders.tessellation_evaluation_shader << config.tess_evaluation_shader.c_str();
        }
    }

    if (!should_abort && is_geom_shader_present)
    {
        should_abort = !KcUtils::ValidateShaderFileName(kStrGeometryStageName, config.geometry_shader, log_msg);
        if (IsInputFileExtGlsl(config.geometry_shader))
        {
            const auto& temp_geom_name = KcUtils::ConstructTempFileName(kTempFileName, kVulkanStageFileSuffix[BePipelineStage::kGeometry]);
            should_abort               = !KcUtils::CopyTextFile(config.geometry_shader, temp_geom_name, LoggingCallback);
            vulkan_options.pipeline_shaders.geometry_shader << temp_geom_name.c_str();
        }
        else
        {
            vulkan_options.pipeline_shaders.geometry_shader << config.geometry_shader.c_str();
        }
    }

    if (!should_abort && is_frag_shader_present)
    {
        should_abort = !KcUtils::ValidateShaderFileName(kStrFragmentStageName, config.fragment_shader, log_msg);
        if (IsInputFileExtGlsl(config.fragment_shader))
        {
            const auto& temp_frag_name = KcUtils::ConstructTempFileName(kTempFileName, kVulkanStageFileSuffix[BePipelineStage::kFragment]);
            should_abort               = !KcUtils::CopyTextFile(config.fragment_shader, temp_frag_name, LoggingCallback);
            vulkan_options.pipeline_shaders.fragment_shader << temp_frag_name.c_str();
        }
        else
        {
            vulkan_options.pipeline_shaders.fragment_shader << config.fragment_shader.c_str();
        }
    }

    if (!should_abort && is_comp_shader_present)
    {
        should_abort = !KcUtils::ValidateShaderFileName(kStrComputeStageName, config.compute_shader, log_msg);
        if (IsInputFileExtGlsl(config.compute_shader))
        {
            const auto& temp_comp_name = KcUtils::ConstructTempFileName(kTempFileName, kVulkanStageFileSuffix[BePipelineStage::kCompute]);
            should_abort               = !KcUtils::CopyTextFile(config.compute_shader, temp_comp_name, LoggingCallback);
            vulkan_options.pipeline_shaders.compute_shader << temp_comp_name.c_str();
        }
        else
        {
            vulkan_options.pipeline_shaders.compute_shader << config.compute_shader.c_str();
        }
    }

    if (!should_abort && is_mesh_shader_present)
    {
        should_abort = !KcUtils::ValidateShaderFileName(kStrMeshStageName, config.mesh_shader, log_msg);
        if (IsInputFileExtGlsl(config.mesh_shader))
        {
            const auto& temp_mesh_name = KcUtils::ConstructTempFileName(kTempFileName, kVulkanStageFileSuffix[BePipelineStage::kMesh]);
            should_abort               = !KcUtils::CopyTextFile(config.mesh_shader, temp_mesh_name, LoggingCallback);
            vulkan_options.pipeline_shaders.mesh_shader << temp_mesh_name.c_str();
        }
        else
        {
            vulkan_options.pipeline_shaders.mesh_shader << config.mesh_shader.c_str();
        }
    }

    if (!should_abort && is_task_shader_present)
    {
        should_abort = !KcUtils::ValidateShaderFileName(kStrTaskStageName, config.task_shader, log_msg);
        if (IsInputFileExtGlsl(config.task_shader))
        {
            const auto& temp_task_name = KcUtils::ConstructTempFileName(kTempFileName, kVulkanStageFileSuffix[BePipelineStage::kTask]);
            should_abort               = !KcUtils::CopyTextFile(config.task_shader, temp_task_name, LoggingCallback);
            vulkan_options.pipeline_shaders.task_shader << temp_task_name.c_str();
        }
        else
        {
            vulkan_options.pipeline_shaders.task_shader << config.task_shader.c_str();
        }
    }
    return should_abort;
}

bool ValidateOutputDir(const Config& config, VkOfflineOptions&, std::stringstream& log_msg)
{
    bool should_abort = false;

    bool is_isa_required                   = IsIsaRequired(config);
    bool is_livereg_analysis_required      = (!config.livereg_analysis_file.empty());
    bool is_livereg_sgpr_analysis_required = (!config.sgpr_livereg_analysis_file.empty());
    bool is_block_cfg_required             = (!config.block_cfg_file.empty());
    bool is_inst_cfg_required              = (!config.inst_cfg_file.empty());
    bool is_pipeline_binary_required       = (!config.binary_output_file.empty());
    bool is_il_required                    = (!config.il_file.empty());
    bool is_stats_required                 = (!config.analysis_file.empty());

    if (!should_abort && is_isa_required && !config.isa_file.empty())
    {
        should_abort = !KcUtils::ValidateShaderOutputDir(config.isa_file, log_msg);
    }

    if (!should_abort && is_livereg_analysis_required)
    {
        should_abort = !KcUtils::ValidateShaderOutputDir(config.livereg_analysis_file, log_msg);
    }

    if (!should_abort && is_livereg_sgpr_analysis_required)
    {
        should_abort = !KcUtils::ValidateShaderOutputDir(config.sgpr_livereg_analysis_file, log_msg);
    }

    if (!should_abort && is_block_cfg_required)
    {
        should_abort = !KcUtils::ValidateShaderOutputDir(config.block_cfg_file, log_msg);
    }

    if (!should_abort && is_inst_cfg_required)
    {
        should_abort = !KcUtils::ValidateShaderOutputDir(config.inst_cfg_file, log_msg);
    }

    if (!should_abort && is_il_required)
    {
        should_abort = !KcUtils::ValidateShaderOutputDir(config.il_file, log_msg);
    }

    if (!should_abort && is_stats_required)
    {
        should_abort = !KcUtils::ValidateShaderOutputDir(config.analysis_file, log_msg);
    }

    if (!should_abort && is_pipeline_binary_required)
    {
        should_abort = !KcUtils::ValidateShaderOutputDir(config.binary_output_file, log_msg);
    }

    return should_abort;
}

void AdjustRenderingPipelineOutputFileNames(const Config&      config,
                                            const std::string& device,
                                            VkOfflineOptions&  vulkan_options,
                                            std::stringstream& warning_msg,
                                            bool&              status)
{
    bool is_isa_required                   = IsIsaRequired(config);
    bool is_livereg_analysis_required      = (!config.livereg_analysis_file.empty());
    bool is_livereg_sgpr_analysis_required = (!config.sgpr_livereg_analysis_file.empty());
    bool is_block_cfg_required             = (!config.block_cfg_file.empty());
    bool is_inst_cfg_required              = (!config.inst_cfg_file.empty());
    bool is_il_required                    = (!config.il_file.empty());
    bool is_stats_required                 = (!config.analysis_file.empty());
    bool is_pipe_input                     = (!config.pipe_file.empty());

    gtString device_gt_str;
    device_gt_str << device.c_str();

    // Set the target device for the backend.
    vulkan_options.target_device_name = device;

    // Track the .pipe input based on user configuration.
    if (is_pipe_input)
    {
        vulkan_options.pipe_file = config.pipe_file;
    }

    // Lower case of the device name to be used for generating output paths.
    std::string device_to_lower = RgaSharedUtils::ToLower(device);

    // Set the optimization level.
    if (config.opt_level == -1 || config.opt_level == 0 || config.opt_level == 1)
    {
        vulkan_options.optimization_level = config.opt_level;
    }
    else
    {
        vulkan_options.optimization_level = -1;
        warning_msg << kStrWarningVkOfflineIncorrectOptLevel << std::endl;
    }

    // Adjust the output file names to the device and shader type.
    if (is_isa_required)
    {
        // We must generate the ISA binaries (we will delete them in the end of the process).
        vulkan_options.is_amd_isa_binaries_required = true;
        std::string adjusted_base_file_name         = KcUtils::AdjustBaseFileNameBinary(config.binary_output_file, device);
        status &=
            KcUtils::AdjustRenderingPipelineOutputFileNames(adjusted_base_file_name, "", "isabin", device_to_lower, vulkan_options.isa_binary_output_files);

        if (is_isa_required)
        {
            vulkan_options.is_amd_isa_disassembly_required = true;
            std::string adjusted_base_file_name_isa        = KcUtils::AdjustBaseFileNameIsaDisassembly(config.isa_file, device);

            status &= KcUtils::AdjustRenderingPipelineOutputFileNames(
                adjusted_base_file_name_isa, "", kStrDefaultExtensionIsa, device_to_lower, vulkan_options.isa_disassembly_output_files);
        }
    }

    // Adjust the output file names to the device and shader type.
    vulkan_options.is_pipeline_binary_required = true;
    vulkan_options.is_line_numbers_required    = config.is_line_numbers_required;
    bool is_pipeline_binary_required           = (!config.binary_output_file.empty());
    if (is_pipeline_binary_required)
    {
        KcUtils::ConstructOutputFileName(config.binary_output_file, "", "bin", "", device, vulkan_options.pipeline_binary);
    }
    else
    {
        vulkan_options.pipeline_binary = KcUtils::ConstructTempFileName("rga-temp-out", "bin");
    }

    if (is_il_required)
    {
        vulkan_options.is_amd_pal_disassembly_required = true;
        std::string adjusted_base_file_name            = KcUtils::AdjustBaseFileNameIlDisassembly(config.il_file, device);
        status &= KcUtils::AdjustRenderingPipelineOutputFileNames(
            adjusted_base_file_name, "", kStrDefaultExtensionAmdil, device_to_lower, vulkan_options.pal_il_disassembly_output_files);
    }

    if (is_stats_required)
    {
        vulkan_options.is_stats_required    = true;
        std::string adjusted_base_file_name = KcUtils::AdjustBaseFileNameStats(config.analysis_file, device);
        status &= KcUtils::AdjustRenderingPipelineOutputFileNames(
            adjusted_base_file_name, kStrDefaultExtensionStats, kStrDefaultExtensionCsv, device_to_lower, vulkan_options.stats_output_files);
    }

    // Live register analysis.
    if (is_livereg_analysis_required)
    {
        vulkan_options.is_livereg_required  = true;
        std::string adjusted_base_file_name = KcUtils::AdjustBaseFileNameLivereg(config.livereg_analysis_file, device);
        status &= KcUtils::AdjustRenderingPipelineOutputFileNames(
            adjusted_base_file_name, kStrDefaultExtensionLivereg, kStrDefaultExtensionText, device_to_lower, vulkan_options.livereg_output_files);
    }

    // Live sgpr register analysis.
    if (is_livereg_sgpr_analysis_required)
    {
        vulkan_options.is_livereg_sgpr_required = true;
        std::string adjusted_base_file_name     = KcUtils::AdjustBaseFileNameLiveregSgpr(config.sgpr_livereg_analysis_file, device);
        status &= KcUtils::AdjustRenderingPipelineOutputFileNames(
            adjusted_base_file_name, kStrDefaultExtensionLiveregSgpr, kStrDefaultExtensionText, device_to_lower, vulkan_options.livereg_sgpr_output_files);
    }

    // CFG.
    if (is_block_cfg_required)
    {
        std::string adjusted_base_file_name = KcUtils::AdjustBaseFileNameCfg(config.block_cfg_file, device);
        status &= KcUtils::AdjustRenderingPipelineOutputFileNames(
            adjusted_base_file_name, KC_STR_DEFAULT_CFG_SUFFIX, kStrDefaultExtensionDot, device_to_lower, vulkan_options.cfg_output_files);
    }

    if (is_inst_cfg_required)
    {
        std::string adjusted_base_file_name = KcUtils::AdjustBaseFileNameCfg(config.inst_cfg_file, device);
        status &= KcUtils::AdjustRenderingPipelineOutputFileNames(
            adjusted_base_file_name, KC_STR_DEFAULT_CFG_SUFFIX, kStrDefaultExtensionDot, device_to_lower, vulkan_options.cfg_output_files);
    }
}

void LogErrorStatus(beKA::beStatus status, const gtString& build_error_log, std::stringstream& log_msg)
{
    log_msg << kStrInfoFailed << std::endl;

    switch (status)
    {
    case kBeStatusVulkanAmdllpcCompilationFailure:
        log_msg << build_error_log.asASCIICharArray();
        break;
    case kBeStatusVulkanAmdllpcLaunchFailure:
        log_msg << kStrErrorCannotInvokeCompiler << std::endl;
        break;
    case kBeStatusVulkanNoInputFile:
        log_msg << kStrErrorNoInputFile << std::endl;
        break;
    case KBeStatusVulkanMixedInputFiles:
        log_msg << kStrErrorVkOfflineMixedInputFiles << std::endl;
        break;
    case kBeStatusFailedOutputVerification:
        log_msg << kStrErrorOutputFileVerificationFailed << std::endl;
        break;
    }
}

void GetBeProgramPipelineFiles(const BeProgramPipeline& files, std::vector<std::string>& fileStrings)
{
    auto append = [](const gtString& filename, std::vector<std::string>& filenameVec) {
        if (!filename.isEmpty() && KcUtils::FileNotEmpty(filename.asASCIICharArray()))
        {
            filenameVec.push_back(filename.asASCIICharArray());
        }
    };

    append(files.vertex_shader, fileStrings);
    append(files.tessellation_control_shader, fileStrings);
    append(files.tessellation_evaluation_shader, fileStrings);
    append(files.geometry_shader, fileStrings);
    append(files.fragment_shader, fileStrings);
    append(files.compute_shader, fileStrings);
    append(files.mesh_shader, fileStrings);
    append(files.task_shader, fileStrings);
}

void DeleteTempFiles(const Config& config, const VkOfflineOptions& vulkan_options)
{
    // Delete temporary files
    std::vector<std::string> temp_files;

    bool is_isa_required = IsIsaRequired(config);
    if (is_isa_required && config.isa_file.empty())
    {
        GetBeProgramPipelineFiles(vulkan_options.isa_disassembly_output_files, temp_files);
    }
    if (is_isa_required)
    {
        // Remove the temporary "ISA binary" files.
        GetBeProgramPipelineFiles(vulkan_options.isa_binary_output_files, temp_files);
    }

    bool is_pipeline_binary_required = (!config.binary_output_file.empty());
    if (!is_pipeline_binary_required)
    {
        temp_files.push_back(vulkan_options.pipeline_binary);
    }

    bool is_vert_shader_present            = (!config.vertex_shader.empty());
    bool is_tess_control_shader_present    = (!config.tess_control_shader.empty());
    bool is_tess_evaluation_shader_present = (!config.tess_evaluation_shader.empty());
    bool is_geom_shader_present            = (!config.geometry_shader.empty());
    bool is_frag_shader_present            = (!config.fragment_shader.empty());
    bool is_comp_shader_present            = (!config.compute_shader.empty());
    bool is_mesh_shader_present            = (!config.mesh_shader.empty());
    bool is_task_shader_present            = (!config.task_shader.empty());
    if (is_vert_shader_present && IsInputFileExtGlsl(config.vertex_shader))
    {
        temp_files.push_back(vulkan_options.pipeline_shaders.vertex_shader.asASCIICharArray());
    }
    if (is_tess_control_shader_present && IsInputFileExtGlsl(config.tess_control_shader))
    {
        temp_files.push_back(vulkan_options.pipeline_shaders.tessellation_control_shader.asASCIICharArray());
    }
    if (is_tess_evaluation_shader_present && IsInputFileExtGlsl(config.tess_evaluation_shader))
    {
        temp_files.push_back(vulkan_options.pipeline_shaders.tessellation_evaluation_shader.asASCIICharArray());
    }
    if (is_geom_shader_present && IsInputFileExtGlsl(config.geometry_shader))
    {
        temp_files.push_back(vulkan_options.pipeline_shaders.geometry_shader.asASCIICharArray());
    }
    if (is_frag_shader_present && IsInputFileExtGlsl(config.fragment_shader))
    {
        temp_files.push_back(vulkan_options.pipeline_shaders.fragment_shader.asASCIICharArray());
    }
    if (is_comp_shader_present && IsInputFileExtGlsl(config.compute_shader))
    {
        temp_files.push_back(vulkan_options.pipeline_shaders.compute_shader.asASCIICharArray());
    }
    if (is_mesh_shader_present && IsInputFileExtGlsl(config.mesh_shader))
    {
        temp_files.push_back(vulkan_options.pipeline_shaders.mesh_shader.asASCIICharArray());
    }
    if (is_task_shader_present && IsInputFileExtGlsl(config.task_shader))
    {
        temp_files.push_back(vulkan_options.pipeline_shaders.task_shader.asASCIICharArray());
    }

    KcUtilsVulkan::DeleteTempFiles(temp_files);
}

void GetBeVkPipelineFileNames(const Config&           config,
                              const VkOfflineOptions& vulkan_options,
                              BePipelineFiles&      spv_files,
                              BePipelineFiles&      isa_files,
                              BePipelineFiles&      stats_files)
{
    bool is_vert_shader_present = (!config.vertex_shader.empty());
    if (is_vert_shader_present)
    {
        spv_files[kVertex]   = vulkan_options.pipeline_shaders.vertex_shader.asASCIICharArray();
        isa_files[kVertex]   = vulkan_options.isa_disassembly_output_files.vertex_shader.asASCIICharArray();
        stats_files[kVertex] = vulkan_options.stats_output_files.vertex_shader.asASCIICharArray();
    }
    bool is_tess_control_shader_present = (!config.tess_control_shader.empty());
    if (is_tess_control_shader_present)
    {
        spv_files[kTessellationControl]   = vulkan_options.pipeline_shaders.tessellation_control_shader.asASCIICharArray();
        isa_files[kTessellationControl]   = vulkan_options.isa_disassembly_output_files.tessellation_control_shader.asASCIICharArray();
        stats_files[kTessellationControl] = vulkan_options.stats_output_files.tessellation_control_shader.asASCIICharArray();
    }
    bool is_tess_evaluation_shader_present = (!config.tess_evaluation_shader.empty());
    if (is_tess_evaluation_shader_present)
    {
        spv_files[kTessellationEvaluation]   = vulkan_options.pipeline_shaders.tessellation_evaluation_shader.asASCIICharArray();
        isa_files[kTessellationEvaluation]   = vulkan_options.isa_disassembly_output_files.tessellation_evaluation_shader.asASCIICharArray();
        stats_files[kTessellationEvaluation] = vulkan_options.stats_output_files.tessellation_evaluation_shader.asASCIICharArray();
    }
    bool is_geom_shader_present = (!config.geometry_shader.empty());
    if (is_geom_shader_present)
    {
        spv_files[kGeometry]   = vulkan_options.pipeline_shaders.geometry_shader.asASCIICharArray();
        isa_files[kGeometry]   = vulkan_options.isa_disassembly_output_files.geometry_shader.asASCIICharArray();
        stats_files[kGeometry] = vulkan_options.stats_output_files.geometry_shader.asASCIICharArray();
    }
    bool is_frag_shader_present = (!config.fragment_shader.empty());
    if (is_frag_shader_present)
    {
        spv_files[kFragment]   = vulkan_options.pipeline_shaders.fragment_shader.asASCIICharArray();
        isa_files[kFragment]   = vulkan_options.isa_disassembly_output_files.fragment_shader.asASCIICharArray();
        stats_files[kFragment] = vulkan_options.stats_output_files.fragment_shader.asASCIICharArray();
    }
    bool is_comp_shader_present = (!config.compute_shader.empty());
    if (is_comp_shader_present)
    {
        spv_files[kCompute]   = vulkan_options.pipeline_shaders.compute_shader.asASCIICharArray();
        isa_files[kCompute]   = vulkan_options.isa_disassembly_output_files.compute_shader.asASCIICharArray();
        stats_files[kCompute] = vulkan_options.stats_output_files.compute_shader.asASCIICharArray();
    }
    bool is_mesh_shader_present = (!config.mesh_shader.empty());
    if (is_mesh_shader_present)
    {
        spv_files[kMesh]   = vulkan_options.pipeline_shaders.mesh_shader.asASCIICharArray();
        isa_files[kMesh]   = vulkan_options.isa_disassembly_output_files.mesh_shader.asASCIICharArray();
        stats_files[kMesh] = vulkan_options.stats_output_files.mesh_shader.asASCIICharArray();
    }
    bool is_task_shader_present = (!config.task_shader.empty());
    if (is_task_shader_present)
    {
        spv_files[kTask]   = vulkan_options.pipeline_shaders.task_shader.asASCIICharArray();
        isa_files[kTask]   = vulkan_options.isa_disassembly_output_files.task_shader.asASCIICharArray();
        stats_files[kTask] = vulkan_options.stats_output_files.task_shader.asASCIICharArray();
    }
}

bool KcCLICommanderVkOffline::RunCompileCommands(const Config& config, LoggingCallbackFunction callback)
{
    log_callback_ = callback;
    bool status   = true;

    // Output stream.
    std::stringstream log_msg, warning_msg;

    bool should_abort                    = false;
    bool is_stageless_input_file_present = false;

    // This mode can never target an AGPR-capable device; warn rather than silently no-op.
    if (!config.agpr_livereg_analysis_file.empty())
    {
        std::cout << kStrWarningLiveregAgprNotSupportedForMode << kStrWarningSkipping << std::endl;
    }

    // Fatal error. This should not happen unless we have an allocation problem.
    if (vulkan_builder_ == nullptr)
    {
        should_abort = true;
        log_msg << kStrErrorMemoryAllocationFailure << std::endl;
    }

    // Options to be passed to the backend.
    VkOfflineOptions vulkan_options(config.mode);
    // Input validation.
    if (!should_abort)
    {
        should_abort = ValidateInputFiles(config, vulkan_options, is_stageless_input_file_present, log_msg);
    }
    // Validate the output directories.
    if (!should_abort)
    {
        should_abort = ValidateOutputDir(config, vulkan_options, log_msg);
    }

    if (!should_abort)
    {
        // Set the log callback for the backend.
        vulkan_builder_->SetLog(callback);

        // If the user did not specify any device, we should use all supported devices.
        std::set<std::string> target_devices;
        std::set<std::string> target_devices_tmp;

        if (supported_devices_cache_.empty())
        {
            // We need to populate the list of supported devices.
            bool is_device_list_extracted = GetSupportedDevices();
            if (!is_device_list_extracted)
            {
                std::stringstream error_msg;
                error_msg << kStrErrorCannotExtractSupportedDeviceList << std::endl;
                should_abort = true;
            }
        }

        if (!should_abort)
        {
            InitRequestedAsicList(config.asics, config.mode, supported_devices_cache_, target_devices_tmp, false);

            // Filter unsupported targets.
            const auto& unsupported = BeProgramBuilderVkOffline::GetUnsupportedDevices();
            for (const std::string device_name : target_devices_tmp)
            {
                if (unsupported.find(device_name) == unsupported.end())
                {
                    target_devices.insert(device_name);
                }
            }

            KcUtilsVulkan vk_util(output_metadata_, "", log_callback_, kVulkanStageFileSuffix);

            if (!config.session_summary_file.empty())
            {
                std::vector<std::string> asic_names(target_devices.begin(), target_devices.end());
                KcCliIsaSpecLoader::LoadIsaSpecsFromXML(true, config.include_target_metadata, asic_names);
            }

            for (const std::string& device : target_devices)
            {
                // Generate the output message.
                log_msg << kStrInfoCompiling << device << "... ";

                // Adjust Rendering Pipeline Output FileNames.
                AdjustRenderingPipelineOutputFileNames(config, device, vulkan_options, warning_msg, status);
                if (!status)
                {
                    log_msg << kStrErrorFailedToAdjustFileName << std::endl;
                    should_abort = true;
                    break;
                }

                // Save original shader paths before line-numbers pre-compilation, which mutates
                // vulkan_options in place. The temp SPV files are deleted each iteration, so we
                // must restore the originals before the next ASIC can re-compile from GLSL.
                gtString orig_vs   = vulkan_options.pipeline_shaders.vertex_shader;
                gtString orig_tcs  = vulkan_options.pipeline_shaders.tessellation_control_shader;
                gtString orig_tes  = vulkan_options.pipeline_shaders.tessellation_evaluation_shader;
                gtString orig_gs   = vulkan_options.pipeline_shaders.geometry_shader;
                gtString orig_fs   = vulkan_options.pipeline_shaders.fragment_shader;
                gtString orig_cs   = vulkan_options.pipeline_shaders.compute_shader;
                gtString orig_mesh = vulkan_options.pipeline_shaders.mesh_shader;
                gtString orig_task = vulkan_options.pipeline_shaders.task_shader;

                // When line correlation is requested and the input is GLSL, pre-compile each stage
                // through glslang with -g to produce SPIR-V with OpLine debug info. Replace the GLSL
                // input paths with the compiled SPIR-V paths so that amdllpc receives debug-aware SPIR-V.
                // For SPIR-V inputs, debug info must already be embedded in the binary.
                if (config.is_line_numbers_required && (config.is_spv_input || config.is_spv_txt_input))
                {
                    std::cout << kStrWarningLineNumbersSpvInput << std::endl;
                }
                std::vector<std::string> temp_spv_files;
                if (config.is_line_numbers_required && !config.is_spv_input && !config.is_spv_txt_input && config.mode == beKA::RgaMode::kModeVkOffline)
                {
                    struct StageInfo
                    {
                        gtString&       shader_path;
                        BePipelineStage stage;
                    };
                    StageInfo stages[] = {
                        {vulkan_options.pipeline_shaders.vertex_shader, BePipelineStage::kVertex},
                        {vulkan_options.pipeline_shaders.tessellation_control_shader, BePipelineStage::kTessellationControl},
                        {vulkan_options.pipeline_shaders.tessellation_evaluation_shader, BePipelineStage::kTessellationEvaluation},
                        {vulkan_options.pipeline_shaders.geometry_shader, BePipelineStage::kGeometry},
                        {vulkan_options.pipeline_shaders.fragment_shader, BePipelineStage::kFragment},
                        {vulkan_options.pipeline_shaders.compute_shader, BePipelineStage::kCompute},
                        {vulkan_options.pipeline_shaders.mesh_shader, BePipelineStage::kMesh},
                        {vulkan_options.pipeline_shaders.task_shader, BePipelineStage::kTask},
                    };
                    for (auto& [shader_path, stage] : stages)
                    {
                        if (!shader_path.isEmpty())
                        {
                            std::string    src_file = shader_path.asASCIICharArray();
                            std::string    spv_file = KcUtils::ConstructTempFileName("rga-glsl-to-spv", "spv");
                            std::string    error_text;
                            beKA::beStatus spv_status = beProgramBuilderVulkan::CompileSrcToSpirvBinary(config, src_file, spv_file, stage, false, error_text);
                            if (spv_status == kBeStatusSuccess && KcUtils::FileNotEmpty(spv_file))
                            {
                                shader_path.makeEmpty();
                                shader_path << spv_file.c_str();
                                temp_spv_files.push_back(spv_file);
                            }
                            else if (!error_text.empty())
                            {
                                log_msg << error_text << std::endl;
                            }
                        }
                    }
                }

                // A handle for canceling the build. Currently not in use.
                bool should_cancel = false;

                // Compile.
                gtString       build_error_log;
                beKA::beStatus compilation_status = kBeStatusGeneralFailed;
                compilation_status = vulkan_builder_->CompileWithAmdllpc(vulkan_options, should_cancel, config.print_process_cmd_line, build_error_log);
                if (compilation_status == kBeStatusSuccess)
                {
                    log_msg << kStrInfoSuccess << std::endl;

                    std::string       error_msg;
                    BePipelineFiles spv_files, isa_files, stats_files;
                    GetBeVkPipelineFileNames(config, vulkan_options, spv_files, isa_files, stats_files);

                    std::map<std::string, std::string> shader_to_disassembly;
                    BeVkPipelineWaveSizes              wave_sizes;
                    wave_sizes.fill(beWaveSize::kWave64);
                    BeVkPipelineShaderHashes           shader_hashes;
                    BeAmdPalMetaData::PipelineMetaData pipeline;

                    compilation_status = beProgramBuilderVulkan::LlvmObjdumpBinaryToDisassembly(vulkan_options.pipeline_binary,
                                                                                                device,
                                                                                                config.compiler_bin_path,
                                                                                                config.is_line_numbers_required,
                                                                                                isa_files,
                                                                                                config.print_process_cmd_line,
                                                                                                pipeline,
                                                                                                shader_to_disassembly,
                                                                                                wave_sizes,
                                                                                                shader_hashes,
                                                                                                error_msg);
                    if (compilation_status == kBeStatusSuccess)
                    {
                        StoreOutputFilesToOutputMD(device, spv_files, isa_files, stats_files, wave_sizes, shader_hashes);
                        vk_util.ExtractStatistics(config, device, pipeline, shader_to_disassembly);
                    }
                }
                else
                {
                    LogErrorStatus(compilation_status, build_error_log, log_msg);
                }

                // Clean up temporary SPIR-V files from GLSL pre-compilation.
                for (const auto& spv : temp_spv_files)
                {
                    BeUtils::DeleteFileFromDisk(spv);
                }

                // Restore original shader paths so the next ASIC iteration starts from GLSL.
                vulkan_options.pipeline_shaders.vertex_shader                   = orig_vs;
                vulkan_options.pipeline_shaders.tessellation_control_shader     = orig_tcs;
                vulkan_options.pipeline_shaders.tessellation_evaluation_shader  = orig_tes;
                vulkan_options.pipeline_shaders.geometry_shader                 = orig_gs;
                vulkan_options.pipeline_shaders.fragment_shader                 = orig_fs;
                vulkan_options.pipeline_shaders.compute_shader                  = orig_cs;
                vulkan_options.pipeline_shaders.mesh_shader                     = orig_mesh;
                vulkan_options.pipeline_shaders.task_shader                     = orig_task;

                // Print the message for the current device.
                callback(log_msg.str());

                // Clear the output stream for the next iteration.
                log_msg.str("");
            }

            vk_util.RunPostProcessingSteps(config);

            if (!config.session_summary_file.empty())
            {
                GenerateSessionSummary(config);
            }

            DeleteTempFiles(config, vulkan_options);
        }
    }
    else
    {
        log_msg << kStrInfoAborting << std::endl;
    }

    // Print the output message.
    if (callback != nullptr)
    {
        callback(log_msg.str());
        callback(warning_msg.str());
    }

    return true;
}

bool KcCLICommanderVkOffline::RunPostCompileSteps(const Config& config)
{
    bool ret = false;

    KcUtilsVulkan util(output_metadata_, "", log_callback_, kVulkanStageFileSuffix);

    if (!config.session_metadata_file.empty())
    {
        ret = util.GenerateSessionMetadata(config);
        if (!ret)
        {
            RgLog::stdOut << kStrErrorFailedToGenerateSessionMetdata << std::endl;
        }
    }

    return ret;
}

bool KcCLICommanderVkOffline::PrintAsicList(const Config&)
{
    std::set<std::string> targets;
    return KcUtils::PrintAsicList(targets, BeProgramBuilderVkOffline::GetUnsupportedDevices());
}

bool KcCLICommanderVkOffline::GenerateSessionSummary(const Config& config)
{
    bool ret = !config.session_summary_file.empty() && !output_metadata_.empty();
    if (ret)
    {
        RgaAnalysisSummary summary;

        for (const auto& [device, stage_array] : output_metadata_)
        {
            RgaAnalysisSummary::AnalysisResult result;
            result.target_architecture_ = device;
            if (config.include_target_metadata)
            {
                beKA::BeIsaSpecExplorer::PopulateFromSpec(device, result.target_architecture_metadata_);
            }
            result.output_.api_ = kStrRgaModeVkOffline;

            for (int stage = 0; stage < BePipelineStage::kCount; stage++)
            {
                const RgOutputFiles& out = stage_array[stage];
                if (out.isa_file.empty())
                {
                    continue;
                }
                if (!out.input_file.empty())
                {
                    result.inputs_.inputs_.push_back(out.input_file);
                }
                std::string stage_name;
                RgaEntryTypeUtils::GetEntryTypeStr(out.entry_type, stage_name);
                RgaAnalysisSummary::Kernel kernel;
                if (KcUtils::GenerateKernelSummary(device, stage_name, out, kernel, log_callback_, config.print_process_cmd_line))
                {
                    kernel.kernel_id_ = static_cast<int>(result.output_.kernels_.size());
                    result.output_.kernels_.push_back(std::move(kernel));
                }
            }

            if (result.inputs_.inputs_.empty())
            {
                if (!config.pipe_file.empty())
                {
                    result.inputs_.inputs_.push_back(config.pipe_file);
                }
                else
                {
                    result.inputs_.inputs_ = config.input_files;
                }
            }

            if (!result.output_.kernels_.empty())
            {
                summary.results_.push_back(std::move(result));
            }
        }

        ret = KcXmlWriter::WriteAnalysisSummaryToFile(summary, config.session_summary_file);
        if (!ret)
        {
            RgLog::stdOut << kStrErrorFailedToGenerateSessionSummary << std::endl;
        }
    }
    return ret;
}

void KcCLICommanderVkOffline::StoreOutputFilesToOutputMD(const std::string&               device,
                                                         const BePipelineFiles&         spvFiles,
                                                         const BePipelineFiles&         isaFiles,
                                                         const BePipelineFiles&         statsFiles,
                                                         const BeVkPipelineWaveSizes&     wave_sizes,
                                                         const BeVkPipelineShaderHashes&  shader_hashes)
{
    // Check if the output Metadata for this device already exists.
    // It exists if some of shader files are GLSL/HLSL or SPIR-V text files. In that case,
    // the metadata has been created during pre-compiling the shaders to SPIR-V binary format
    bool device_md_exists = (output_metadata_.find(device) != output_metadata_.end());
    if (!device_md_exists)
    {
        RgVkOutputMetadata md;
        RgOutputFiles      out_files(device);
        md.fill(out_files);
        output_metadata_[device] = md;
    }

    RgVkOutputMetadata& device_md = output_metadata_[device];
    for (int stage = 0; stage < BePipelineStage::kCount; stage++)
    {
        if (!spvFiles[stage].empty())
        {
            // If the "input file" in the metadata for this stage is non-empty, keep it there (it's the path to the
            // GLSL/HLSL/spv-text file that was pre-compiled to a temporary SPIR-V binary file).
            // If it's empty, store the spv file path as an "input file".
            RgOutputFiles& stage_md = device_md[stage];
            if (stage_md.input_file.empty())
            {
                stage_md.input_file = spvFiles[stage];
                stage_md.entry_type = beProgramBuilderBinary::GetEntryType(beProgramBuilderBinary::ApiEnum::kVulkan, stage);
                stage_md.device     = device;
            }
            stage_md.isa_file        = isaFiles[stage];
            stage_md.stats_file      = statsFiles[stage];
            stage_md.wave_size       = wave_sizes[stage];
            stage_md.api_shader_hash = shader_hashes[stage];
        }
    }
}
