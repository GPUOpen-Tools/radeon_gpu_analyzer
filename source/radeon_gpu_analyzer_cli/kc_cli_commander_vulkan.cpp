//=============================================================================
/// Copyright (c) 2020-2026 Advanced Micro Devices, Inc. All rights reserved.
/// @author AMD Developer Tools Team
/// @file
/// @brief Implementation for CLI Commander interface for compiling with the Vulkan.
//=============================================================================

// C++.
#include <cassert>
#include <fstream>
#include <iterator>
#include <array>
#include <map>
#include <algorithm>

#include "external/amdt_os_wrappers/Include/osFilePath.h"
#include "external/vulkan/tools/include/spirv_cross/spirv_cross.hpp"

// Shared.
#include "common/rga_cli_defs.h"
#include "common/rg_log.h"
#include "common/rga_shared_utils.h"

// Backend.
#include "radeon_gpu_analyzer_backend/be_analysis_summary.h"
#include "radeon_gpu_analyzer_backend/be_data_types.h"
#include "radeon_gpu_analyzer_backend/be_isa_spec_metadata.h"
#include "radeon_gpu_analyzer_backend/be_program_builder_binary.h"
#include "radeon_gpu_analyzer_backend/be_program_builder_vk_offline.h"
#include "radeon_gpu_analyzer_backend/be_program_builder_vulkan.h"
#include "radeon_gpu_analyzer_backend/be_string_constants.h"
#include "radeon_gpu_analyzer_backend/be_utils.h"

// Local.
#include "radeon_gpu_analyzer_cli/kc_cli_commander_vulkan.h"
#include "radeon_gpu_analyzer_cli/kc_cli_commander_vk_offline.h"
#include "radeon_gpu_analyzer_cli/kc_cli_isa_spec_loader.h"
#include "radeon_gpu_analyzer_cli/kc_cli_string_constants.h"
#include "radeon_gpu_analyzer_cli/kc_utils.h"
#include "radeon_gpu_analyzer_cli/kc_utils_vulkan.h"
#include "radeon_gpu_analyzer_cli/kc_xml_writer.h"

using namespace beKA;

// Constants.

// Magic number for SPIR-V binary files (SPIR-V Spec, par. 3.1)
static const uint32_t SPV_BINARY_MAGIC_NUMBER = spv::MagicNumber;

// Default name for temporary files.
static const std::string kStrVulkanTempValidationInfoFilename = "rga-vk-validation-info";

// Temp file suffix for all devices.
static const std::string kStrVulkanFileSuffixAllDevices = "all-devices";

// The name of the VK_LOADER_DEBUG environment variable.
static const std::string kStrVulkanVkLoaderDebugEnvVarName = "VK_LOADER_DEBUG";

// Suffixes for stage-specific output files - cont.
// We need to keep these separate from the default ones
// since the default container is being accessed using the
// [] operator and are the items are assumed to be in order.
static const std::vector<std::string> kVulkanStageFileSuffix1 = {"vs", "fs", "glsl"};

// Error messages.
static const char* kStrErrorVulkanFailedToConvertStats          = "Error: failed to convert Vulkan driver statistics to RGA format.";
static const char* kStrErrorVulkanAssembleNoOutputFile          = "Error: output file path for assembled SPIR-V file not provided.";
static const char* kStrErrorVulkanInvalidNumArgs                = "Error: invalid number of arguments.";
static const char* kStrErrorVulkanFailedToGetTargets            = "Error: failed to get the list of target GPUs.";
static const char* kStrErrorVulkanFailedToGetAdapters           = "Error: failed to get the list of compatible display adapters installed on the system.";
static const char* kStrErrorVulkanDevicesNotSupported           = "Error: specified GPUs are not supported: ";
static const char* kStrErrorVulkanFailedToAssembleSpirv         = "Error: failed to assemble SPIR-V text file: ";
static const char* kStrErrorVulkanFailedToDisassembleSpirv      = "Error: failed to disassemble SPIR-V binary file: ";
static const char* kStrErrorVulkanSpirvAssemblerErrorMessage    = "SPIR-V assembler error message:";
static const char* kStrErrorVulkanSpirvDisassemblerErrorMessage = "SPIR-V disassembler error message:";
static const char* kStrErrorVulkanFailedToLaunchBackend         = "Error: failed to launch the Vulkan Backend process.";
static const char* kStrErrorVulkanBackendFailure                = "Error: Vulkan backend compilation failed.";
static const char* kStrErrorVulkanBackendErrorMessage           = "Vulkan backend compiler error message:";
static const char* kStrErrorVulkanFailedToLaunchGlslang         = "Error: failed to launch the Glslang compiler process.";
static const char* kStrErrorVulkanFrontendCompilationFailed     = "Error: Vulkan front-end compilation failed.";
static const char* kStrErrorVulkanPrepprocessFailed             = "Error: failed to preprocess source file: ";
static const char* kStrErrorVulkanFailedToExtractHlslEntries    = "Error: failed to extract HLSL function names.";
static const char* kStrErrorVulkanEntryDetectionWrongLanguage =
    "Error: entry point extraction only supported for HLSL. Please use \"--hlsl\" option to specify the input file explicitly.";
static const char* kStrErrorVulkanGlslangErrorMessage = "Glslang compiler error message:";
static const char* kStrErrorVulkanFailedToDetectInputFileByExtension1 =
    "Error: cannot detect type of input file(s) by extension. Use --hlsl, --spv or --spv-txt option to specify the Vulkan input type.";
static const char* kStrErrorVulkanNoPipelineStageForSpirvExecModel = "Error: failed to find pipeline stage for SPIR-V Execution Model.";
static const char* kStrErrorVulkanFileIsNotSpirvBinary             = "Error: specified file is not a SPIR-V binary: ";
static const char* kStrErrorVulkanGpsoOptionNotSupported           = "Error: invalid option --gpso - not supported by this mode. Did you mean --pso?";
static const char* kStrErrorVulkanNoTargetSpecified =
    "Error: no target device specified. Use the -c or --asic options to specify the target device. For the list of all supported device use the -l option.";
static const char* kStrErrorVulkanFailedToDetectInputFileByExtension2 =
    "Error: cannot detect type of input file(s) by extension: same extension for all input files is expected."
    " Use --hlsl, --spv or --spv-txt option to specify the Vulkan input type.";

// Warnings.
static const char* kStrWarningVulkanFailedToSetEnvVar1 = "Warning: failed to set the ";
static const char* kStrWarningVulkanFailedToSetEnvVar2 = "environment variable.";
static const char* kStrWarningVulkanFallbackToVkOfflineMode =
    "Warning: falling back to building using Vulkan offline mode (-s vk-spv-offline). "
    "The generated ISA disassembly and HW resource usage information might be inaccurate. To get the most accurate results, adjust the pipeline state to match "
    "the shaders and rebuild.";

// Info messages.
static const char* kStrInfoVulkanAssemblingSpirv          = "Assembling SPIR-V text file: ";
static const char* kStrInfoVulkanDisassemblingSpirv       = "Disassembling SPIR-V binary: ";
static const char* kStrInfoVulkanPrecompiling1            = "Pre-compiling ";
static const char* kStrInfoVulkanPrecompiling2            = " shader file ";
static const char* kStrInfoVulkanPrecompiling3            = " to SPIR-V binary";
static const char* kStrInfoVulkanParsingSpirv             = "Parsing SPIR-V binary ";
static const char* kStrVulkanSpirvInfo                    = "SPIR-V Info:";
static const char* kStrVulkanSpirvInfoSavedToFile         = "SPIR-V Info saved to file: ";
static const char* kStrInfoVulkanFallingBackToOfflineMode = "Falling back to vk-spv-offline mode...";

// Map:  SPIR-V execution model --> RGA pipeline stage.
static const std::map<spv::ExecutionModel, BePipelineStage> PIPELINE_STAGE_FOR_SPV_EXEC_MODEL = {
    {spv::ExecutionModel::ExecutionModelFragment, BePipelineStage::kFragment},
    {spv::ExecutionModel::ExecutionModelGeometry, BePipelineStage::kGeometry},
    {spv::ExecutionModel::ExecutionModelGLCompute, BePipelineStage::kCompute},
    {spv::ExecutionModel::ExecutionModelTessellationControl, BePipelineStage::kTessellationControl},
    {spv::ExecutionModel::ExecutionModelTessellationEvaluation, BePipelineStage::kTessellationEvaluation},
    {spv::ExecutionModel::ExecutionModelVertex, BePipelineStage::kVertex}};

// Suffixes for stage-specific output files.
static const std::array<std::string, BePipelineStage::kCount> kVulkanStageFileSuffixDefault = {"vert", "tesc", "tese", "geom", "frag", "comp"};

// File extensions for GLSL source files - default.
static const std::array<std::string, BePipelineStage::kCount> kStrGlslFileExtensions = kVulkanStageFileSuffix;

// File extensions for GLSL source files - additional.
static const std::vector<std::string> kStrGlslFileExtensionsAdditional = kVulkanStageFileSuffix1;

// Pipeline stage names for parsed SPIR-V info.
static const std::array<std::string, BePipelineStage::kCount> kStrPipelineStageNames = kVulkanStageFileSuffix;

// Pipeline stage full names used in text messages.
static const std::array<std::string, BePipelineStage::kCount> kStrPipelineStageNamesFull = {kStrVertexStage,
                                                                                            kStrTessellationControlStageName,
                                                                                            kStrTessellationEvaluationStageName,
                                                                                            kStrGeometryStageName,
                                                                                            kStrFragmentStageName,
                                                                                            kStrComputeStageName};

// HLSL text parser.
// Used to look through specified HLSL program text and extract required data.
// Note: the HLSL text must be preprocessed for accurate results.
class kcHlslParser
{
public:
    kcHlslParser(const std::string& text)
        : text_(text)
        , text_size_(text.size())
    {
    }

    // Extract the function names.
    bool GetFuncNames(std::vector<std::string>& names)
    {
        int    scope_depth = 0;
        char   sym;
        size_t pos = 0;

        while ((pos = Fetch(sym)) != kTextEnd)
        {
            switch (sym)
            {
            case '{':
                scope_depth++;
                break;
            case '}':
                scope_depth--;
                break;
            case '(':
                if (scope_depth == 0)
                {
                    // Store current position and look for matching ')'.
                    size_t par_open  = pos;
                    bool   stop      = false;
                    int    par_depth = 1;

                    while (!stop && (pos = Fetch(sym)) != kTextEnd)
                    {
                        par_depth += (sym == '(' ? 1 : (sym == ')' ? -1 : 0));
                        stop = (sym == ')' && par_depth == 0 ? true : false);
                    }

                    if (stop && sym == ')')
                    {
                        // The function arglist may be followed by a "semantic" specifier, for example:
                        // float4 psMainD3D10( float4 screenSpace : SV_Position ) : COLOR {...}
                        if (Fetch(sym) != kTextEnd)
                        {
                            if (sym == '{' || (sym == ':' && !FetchToken().empty() && Fetch(sym) != kTextEnd && sym == '{'))
                            {
                                MoveCaret(par_open);
                                std::string name = RFetchToken();

                                // If the token preceding the found name is ':', it's a type specifier, not a function name.
                                if (RFetchToken() != ":")
                                {
                                    // We found a function definition.
                                    names.push_back(name);
                                }

                                // Advance the caret position to ")" symbol to continue search.
                                MoveCaret(pos);
                            }
                        }
                    }
                }
                break;
            }
        }

        return (scope_depth == 0);
    }

private:
    // Checks if symbol is space, tab or newline.
    inline bool IsSpace(char sym)
    {
        return (sym == ' ' || sym == '\t' || sym == '\n');
    }

    // Fetch one symbol and increment the caret position. The leading spaces/tabs/newlines are skipped.
    // Returns old caret position or TEXT_END if end of text reached.
    inline size_t Fetch(char& sym)
    {
        while (caret_ < text_size_ && IsSpace(text_[caret_]))
        {
            caret_++;
        }
        sym = (caret_ < text_size_ ? text_[caret_] : 0);
        return (caret_ < text_size_ ? caret_++ : kTextEnd);
    }

    // Skips spaces/tabs/newlines. Shifts the caret position accordingly.
    // Returns updated caret position or TEXT_END if end of text is reached.
    size_t SkipSpaces()
    {
        while (caret_ < text_size_ && IsSpace(text_[caret_]))
        {
            caret_++;
        }
        return (caret_ < text_size_ ? caret_ : kTextEnd);
    }

    // Skips spaces/tabs/newlines in reverse direction. Shifts the caret position accordingly.
    // Returns updated caret position or TEXT_END if beginning of the text is reached.
    // The returned caret position points to the last space before a token (in reverse order).
    size_t RSkipSpaces()
    {
        while (caret_ > 0 && IsSpace(text_[--caret_]))
        {
        }
        return (caret_ + 1 > 0 ? ++caret_ : kTextEnd);
    }

    // Sets caret to the required position.
    void MoveCaret(size_t pos)
    {
        assert(pos < text_size_);
        caret_ = (pos < text_size_ ? pos : caret_);
    }

    // Fetches a token that consisting of letters and numbers, skipping the leading spaces.
    // If the symbol at current caret position is not a letter or number, returns this symbol.
    // If the end of text is reached, returns empty string.
    // Advances the caret position accordingly.
    std::string FetchToken()
    {
        std::string ret;
        if (SkipSpaces() != kTextEnd)
        {
            while (caret_ < text_size_ &&
                   ((text_[caret_] >= 'A' && text_[caret_] <= 'z') || (text_[caret_] >= '0' && text_[caret_] <= '9') || text_[caret_] == '_'))
            {
                ret.push_back(text_[caret_++]);
            }

            if (ret.empty() && caret_ < text_size_)
            {
                ret.push_back(text_[caret_++]);
            }
        }

        return ret;
    }

    // Fetches a token that consisting of letters and numbers, skipping the leading spaces going in reverse direction.
    // Search starts with symbol preceding the current caret position.
    // If the 1st checked symbol is not a letter or number, returns this symbol.
    // If the end of text is reached, returns empty string.
    // Adjusts the caret position accordingly.
    std::string RFetchToken()
    {
        std::string ret;
        if (RSkipSpaces() != kTextEnd)
        {
            caret_--;
            while (caret_ + 1 > 0 && ((text_[caret_] >= 'A' && text_[caret_] <= 'z') || (text_[caret_] >= '0' && text_[caret_] <= '9') || text_[caret_] == '_'))
            {
                ret.push_back(text_[caret_--]);
            }

            if (ret.empty() && caret_ > 0)
            {
                ret.push_back(text_[caret_]);
            }
            else
            {
                caret_++;
            }
        }
        std::reverse(ret.begin(), ret.end());
        return ret;
    }

    std::string  text_;
    size_t       text_size_ = 0;
    size_t       caret_     = 0;
    const size_t kTextEnd   = std::numeric_limits<size_t>::max();
};

// Callback for printing to stdout.
static void LoggingCallback(const std::string& s)
{
    RgLog::stdOut << s.c_str() << std::flush;
}

// Construct per-stage output file names for binary, ISA disassembly and statistics based on base file
// names specified by a user and target GPU name ("device"). "spvFileNames" contains the names of input
// spv files. The output ISA file names will be generated for corresponding non-empty spv file names.
static bool ConstructVkOutputFileNames(const Config&          config,
                                       const std::string&     base_bin_filename,
                                       const std::string&     base_isa_filename,
                                       const std::string&     base_stats_filename,
                                       const std::string&     device,
                                       const BePipelineFiles& spv_filenames,
                                       std::string&           bin_filename,
                                       BePipelineFiles&       isa_filenames,
                                       BePipelineFiles&       stats_filenames)
{
    bool status = true;

    if (!base_bin_filename.empty())
    {
        status = KcUtils::ConstructOutFileName(base_bin_filename,
                                               "",
                                               (!config.should_avoid_binary_device_prefix ? device : ""),
                                               (config.should_avoid_binary_suffix ? "" : kStrVulkanBinaryFileExtension),
                                               bin_filename);
    }
    else if (RgaSharedUtils::IsNavi3AndBeyond(device) && !base_isa_filename.empty())
    {
        status = KcUtils::ConstructOutFileName(kStrDefaultFilenameOutputBinaryFileName,
                                               "",
                                               (!config.should_avoid_binary_device_prefix ? device : ""),
                                               (config.should_avoid_binary_suffix ? "" : kStrVulkanBinaryFileExtension),
                                               bin_filename);
    }

    for (int stage = 0; stage < BePipelineStage::kCount && status; stage++)
    {
        if (!spv_filenames[stage].empty() && status)
        {
            status = status &&
                     KcUtils::ConstructOutFileName(base_isa_filename, kVulkanStageFileSuffix[stage], device, kStrVulkanIsaFileExtension, isa_filenames[stage]);

            status = status && KcUtils::ConstructOutFileName(
                                   base_stats_filename, kVulkanStageFileSuffix[stage], device, kStrVulkanStatsFileExtension, stats_filenames[stage]);
        }
    }

    if (RgaSharedUtils::IsNavi3AndBeyond(device) && !isa_filenames.empty())
    {
        status = KcUtils::ConstructOutFileName(base_bin_filename,
                                               "",
                                               (!config.should_avoid_binary_device_prefix ? device : ""),
                                               (config.should_avoid_binary_suffix ? "" : kStrVulkanBinaryFileExtension),
                                               bin_filename);
    }

    assert(status);
    return status;
}

static void LogPreStep(const std::string& msg, const std::string& device = "")
{
    RgLog::stdOut << msg << device << "... " << std::flush;
}

static void LogResult(bool result)
{
    RgLog::stdOut << (result ? kStrInfoSuccess : kStrInfoFailed) << std::endl;
}

static void LogErrorStatus(beStatus status, const std::string& errMsg)
{
    switch (status)
    {
    case kBeStatusSuccess:
        break;
    case kBeStatusVulkanGlslangLaunchFailed:
        RgLog::stdOut << kStrErrorVulkanFailedToLaunchGlslang << std::endl;
        break;
    case kBeStatusVulkanFrontendCompileFailed:
        RgLog::stdOut << kStrErrorVulkanFrontendCompilationFailed << std::endl;
        if (!errMsg.empty())
        {
            RgLog::stdOut << RgLog::noflush << kStrErrorVulkanGlslangErrorMessage << std::endl;
            RgLog::stdOut << errMsg << std::endl << RgLog::flush;
        }
        break;
    case kBeStatusVulkanBackendLaunchFailed:
        RgLog::stdOut << kStrErrorVulkanFailedToLaunchBackend << std::endl;
        break;
    case kBeStatusVulkanBackendCompileFailed:
        RgLog::stdOut << kStrErrorVulkanBackendFailure << std::endl;
        if (!errMsg.empty())
        {
            RgLog::stdOut << RgLog::noflush << kStrErrorVulkanBackendErrorMessage << std::endl;
            RgLog::stdOut << errMsg << std::endl << RgLog::flush;
        }
        break;
    case kBeStatusConstructIsaFileNameFailed:
        RgLog::stdOut << kStrErrorFailedToAdjustFileName << std::endl;
        break;
    case kBeStatusVulkanParseStatsFailed:
        RgLog::stdOut << kStrErrorVulkanFailedToConvertStats << std::endl;
        break;
    default:
        std::cout << std::endl << (errMsg.empty() ? kStrErrorUnknownCompilationStatus : errMsg) << std::endl;
        break;
    }
}

// Checks if specified file path is a SPIR-V binary file.
static bool IsSpvBinFile(const std::string& file_path)
{
    bool is_spv = false;

    if (KcUtils::FileNotEmpty(file_path))
    {
        std::ifstream file(file_path);
        if (file.good())
        {
            // Read the first 32-bit word of the file and check if it matches the SPIR-V binary magic number.
            uint32_t word;
            if (file.read(reinterpret_cast<char*>(&word), sizeof(word)) && file.good())
            {
                is_spv = (word == SPV_BINARY_MAGIC_NUMBER);
            }
        }
    }

    return is_spv;
}

// Extract the list of entry points and corresponding execution models from the SPIR-V binary file specified by "spvFilePath".
// Extracted entry points are returned in the "entries" vector.
// Returns "true" if succeeded or "false" otherwise.
static bool ExtractSpvEntries(const std::string& spv_file_path, spirv_cross::SmallVector<spirv_cross::EntryPoint>& entries)
{
    bool result = false;
    entries.clear();

    FILE* spv_file = std::fopen(spv_file_path.c_str(), "rb");
    if (spv_file != nullptr)
    {
        std::fseek(spv_file, 0L, SEEK_END);
        std::vector<uint32_t> spv(std::ftell(spv_file) / sizeof(uint32_t));
        std::rewind(spv_file);
        result = (std::fread(spv.data(), sizeof(uint32_t), spv.size(), spv_file) == spv.size());
        if (result)
        {
            spirv_cross::Compiler cmplr(spv);
            entries = cmplr.get_entry_points_and_stages();
            result  = true;
        }
        std::fclose(spv_file);
    }

    return result;
}

// Get the type of Vulkan input type corresponding to the provided file extension:
//  "hlsl" --> HLSL.
//  "spv"  --> SPIR-V binary.
//  "spvasm" --> SPIR-V text.
//  "vert", "frag", etc. --> GLSL.
//  other --> SPIR-V binary.
static RgVulkanInputType GetInputTypeForExt(std::string file_ext)
{
    RgVulkanInputType input_type = RgVulkanInputType::kUnknown;

    if (!file_ext.empty())
    {
        std::transform(file_ext.begin(), file_ext.end(), file_ext.begin(), [](const char& c) { return static_cast<char>(std::tolower(c)); });
        if (std::find(kStrGlslFileExtensions.cbegin(), kStrGlslFileExtensions.cend(), file_ext) != kStrGlslFileExtensions.cend() ||
            std::find(kStrGlslFileExtensionsAdditional.cbegin(), kStrGlslFileExtensionsAdditional.cend(), file_ext) != kStrGlslFileExtensionsAdditional.cend())
        {
            input_type = RgVulkanInputType::kGlsl;
        }
        else if (file_ext == kStrVulkanHlslFileExtension)
        {
            input_type = RgVulkanInputType::kHlsl;
        }
        else if (file_ext == kStrVulkanSpirvFileExtension)
        {
            input_type = RgVulkanInputType::kSpirv;
        }
        else if (file_ext == kStrVulkanSpirvTextFileExtension)
        {
            input_type = RgVulkanInputType::kSpirvTxt;
        }
        else
        {
            input_type = RgVulkanInputType::kSpirv;
        }
    }

    return input_type;
}

// Detect the type of the given Vulkan input file by its extension.
static RgVulkanInputType DetectInputTypeByFileExt(const std::string& file_path)
{
    RgVulkanInputType input_type = RgVulkanInputType::kUnknown;

    // Get the file extension.
    size_t             offset = file_path.rfind('.');
    const std::string& ext    = (offset != std::string::npos && ++offset < file_path.size()) ? file_path.substr(offset) : "";

    // Try to detect the type of shader file by its extension.
    input_type = GetInputTypeForExt(ext);
    if (input_type == RgVulkanInputType::kUnknown)
    {
        RgLog::stdOut << kStrErrorVulkanFailedToDetectInputFileByExtension1 << std::endl;
    }

    return input_type;
}

// Detect the type of vulkan input files.
// Returns an array of input shader types corresponding to the pipeline stages.
static std::array<RgVulkanInputType, BePipelineStage::kCount> DetectInputFiles(const Config& config)
{
    std::array<RgVulkanInputType, BePipelineStage::kCount> ret;
    ret.fill(RgVulkanInputType::kUnknown);

    // Identify the type of input files.
    // 1. If the input types for all stages is specified explicitly ("--hlsl", "--spv", "--spvtxt" options), assume that type.
    if (config.is_hlsl_input)
    {
        ret.fill(RgVulkanInputType::kHlsl);
    }
    else if (config.is_spv_input)
    {
        ret.fill(RgVulkanInputType::kSpirv);
    }
    else if (config.is_spv_txt_input)
    {
        ret.fill(RgVulkanInputType::kHlsl);
    }
    else
    {
        // 2. If the input type for all stages is not explicitly specified.
        std::array<RgVulkanInputType, BePipelineStage::kCount> user_file_types = {config.vert_shader_file_type,
                                                                                  config.tesc_shader_file_type,
                                                                                  config.tese_shader_file_type,
                                                                                  config.geom_shader_file_type,
                                                                                  config.frag_shader_file_type,
                                                                                  config.comp_shader_file_type};

        BePipelineFiles files = {config.vertex_shader,
                                 config.tess_control_shader,
                                 config.tess_evaluation_shader,
                                 config.geometry_shader,
                                 config.fragment_shader,
                                 config.compute_shader};

        // Check if per-stage file type is provided (for example, the "--vert-glsl" option is used).
        // If not, try to detect the shader file type by its extension:
        //  "hlsl" --> HLSL.
        //  "spvasm" --> SPIR-V text.
        //  "vert", "frag", etc. --> GLSL.
        //  other  --> SPIR-V binary.
        for (int stage = BePipelineStage::kVertex; stage < BePipelineStage::kCount; ++stage)
        {
            if (!files[stage].empty())
            {
                ret[stage] = (user_file_types[stage] != RgVulkanInputType::kUnknown ? user_file_types[stage] : DetectInputTypeByFileExt(files[stage]));
            }
        }
    }

    return ret;
}

// Validates that if shader stage files are provided, they exist and are non-empty. Otherwise,
// logs an appropriate message to the console.
static bool IsShaderStageInputValid(const std::string& shader_input_file, const std::string& shader_stage_name)
{
    bool ret = false;
    if (KcUtils::FileNotEmpty(shader_input_file.c_str()))
    {
        ret = true;
    }
    else
    {
        // If shader stage files are provided, they must exist and be non-empty.
        static const std::string STR_VULKAN_ERROR_SOURCE_FILE_FOR          = "Error: source file for ";
        static const std::string STR_VULKAN_ERROR_STAGE_NOT_EXIST_OR_EMPTY = " stage does not exist or is empty: ";

        std::cout << STR_VULKAN_ERROR_SOURCE_FILE_FOR << shader_stage_name << STR_VULKAN_ERROR_STAGE_NOT_EXIST_OR_EMPTY << shader_input_file << std::endl;
    }

    return ret;
};

// Determines if input files are required, and validates them if so.
static bool IsInputValid(const Config& config)
{
    bool ret = false;

    // Determine if an input file is required.
    bool is_input_file_required = (!config.isa_file.empty() || !config.binary_output_file.empty() || !config.analysis_file.empty() ||
                                   !config.livereg_analysis_file.empty() || !config.block_cfg_file.empty() || !config.inst_cfg_file.empty());

    if (is_input_file_required)
    {
        // Note: order of possibleShaderStageFilePaths must be preserved to match
        // pipeline stages in the local std::array STR_PIPELINE_STAGE_FULL_NAMES.
        const std::vector<std::string> possible_shader_stage_file_paths = {config.vertex_shader,
                                                                           config.tess_control_shader,
                                                                           config.tess_evaluation_shader,
                                                                           config.geometry_shader,
                                                                           config.fragment_shader,
                                                                           config.compute_shader};

        // If input is required, user must provide at least one valid shader stage
        // We also need to make sure that no invalid stage combination was provided.
        bool any_shader_stage_provided = false;
        bool all_shader_stages_valid   = true;
        for (uint8_t ii = 0; ii < BePipelineStage::kCount; ii++)
        {
            if (ii < possible_shader_stage_file_paths.size())
            {
                bool is_stage_provided = !possible_shader_stage_file_paths[ii].empty();
                if (is_stage_provided)
                {
                    any_shader_stage_provided = true;
                    all_shader_stages_valid &= IsShaderStageInputValid(possible_shader_stage_file_paths[ii], kStrPipelineStageNamesFull[ii]);
                }
            }
        }

        if (!any_shader_stage_provided)
        {
            const std::string STR_VULKAN_ERROR_NO_INPUT_STAGES = "no valid input file provided for any pipeline stage.";
            std::cout << kStrErrorError << STR_VULKAN_ERROR_NO_INPUT_STAGES;
        }

        if (any_shader_stage_provided && all_shader_stages_valid)
        {
            // Pipeline state file is not provided.
            if (config.pso.empty())
            {
                std::cout << kStrWarningPso1 << kStrWarningPso2;
                if (config.compute_shader.empty())
                {
                    std::cout << kStrWarningPsoGraphics;
                }
                else
                {
                    std::cout << kStrWarningPsoCompute;
                }
                std::cout << kStrWarningPso3 << std::endl;
            }

            ret = true;
        }
    }
    else
    {
        // It is valid to provide no input if none is required.
        ret = true;
    }

    return ret;
}

bool KcCliCommanderVulkan::RunCompileCommands(const Config& config, LoggingCallbackFunction)
{
    bool        status       = false;
    bool        should_abort = false;
    std::string spv_filename;

    should_abort = !IsInputValid(config);

    // This mode can never target an AGPR-capable device; warn rather than silently no-op.
    if (!config.agpr_livereg_analysis_file.empty())
    {
        std::cout << kStrWarningLiveregAgprNotSupportedForMode << kStrWarningSkipping << std::endl;
    }

    if (!config.pso_dx12.empty())
    {
        std::cout << kStrErrorVulkanGpsoOptionNotSupported << std::endl;
        should_abort = true;
    }

    if (!should_abort)
    {
        if (!config.icd_file.empty())
        {
            // If custom ICD location was used, notify the user.
            std::cout << kStrInfoVulkanUsingCustomIcdFile << config.icd_file << std::endl << std::endl;
        }

        if (!config.loader_debug.empty())
        {
            bool is_env_var_set = KcUtils::SetEnvrironmentVariable(kStrVulkanVkLoaderDebugEnvVarName, config.loader_debug);
            assert(is_env_var_set);
            if (!is_env_var_set)
            {
                // Notify the user.
                std::cout << kStrWarningVulkanFailedToSetEnvVar1 << kStrVulkanVkLoaderDebugEnvVarName << " " << kStrWarningVulkanFailedToSetEnvVar2
                          << std::endl;
            }
        }

        // Detect the action requested by user.
        if (!config.spv_bin.empty())
        {
            // Assembling SPIR-V text is required.
            status = AssembleSpv(config);
        }
        else if (!config.spv_txt.empty())
        {
            // Disassembling SPIR-V binary is requested.
            status = DisassembleSpv(config);
        }
        else if (!config.parsed_spv.empty())
        {
            // Parsing SPIR-V binary is requested.
            status = ParseSpv(config);
        }
        else
        {
            if ((status = InitRequestedAsicListVulkan(config)) == true)
            {
                if (!config.session_summary_file.empty())
                {
                    std::vector<std::string> asics(asics_.begin(), asics_.end());
                    KcCliIsaSpecLoader::LoadIsaSpecsFromXML(true, config.include_target_metadata, asics);
                }

                // Detect the type of input files.
                auto input_file_types = DetectInputFiles(config);

                BePipelineFiles inputFiles = {config.vertex_shader,
                                              config.tess_control_shader,
                                              config.tess_evaluation_shader,
                                              config.geometry_shader,
                                              config.fragment_shader,
                                              config.compute_shader};

                BePipelineFiles glslFiles, hlslFiles, spv_txt_files, spv_files;
                bool            is_glsl_hlsl_files_found = false, found_spv_txt_files = false;

                // Collect shader files that have to be pre-compiled to SPIR-V binary format.
                for (int stage = BePipelineStage::kVertex; stage < BePipelineStage::kCount; ++stage)
                {
                    if (input_file_types[stage] == RgVulkanInputType::kGlsl)
                    {
                        glslFiles[stage]         = inputFiles[stage];
                        is_glsl_hlsl_files_found = true;
                    }
                    else if (input_file_types[stage] == RgVulkanInputType::kHlsl)
                    {
                        hlslFiles[stage]         = inputFiles[stage];
                        is_glsl_hlsl_files_found = true;
                    }
                    else if (input_file_types[stage] == RgVulkanInputType::kSpirvTxt)
                    {
                        spv_txt_files[stage] = inputFiles[stage];
                        found_spv_txt_files  = true;
                    }
                    else
                    {
                        spv_files[stage] = inputFiles[stage];
                    }
                }

                // For SPIR-V-only inputs with --line-numbers, debug info must already be embedded in the binary.
                if (config.is_line_numbers_required && !is_glsl_hlsl_files_found)
                {
                    std::cout << kStrWarningLineNumbersSpvInput << std::endl;
                }

                // Pre-compile all glsl or hlsl input files to SPIR-V binaries.
                if (is_glsl_hlsl_files_found)
                {
                    status = status && CompileSourceToSpv(config, glslFiles, hlslFiles, spv_files);
                }

                // Pre-compile all SPIR-V text files to SPIR-V binaries.
                if (found_spv_txt_files)
                {
                    status = status && AssembleSpvTxtInputFiles(config, spv_txt_files, spv_files);
                }

                // Create a per-device copy of the build configuration.
                Config configPerDevice = config;

                if (asics_.empty())
                {
                    std::cout << kStrErrorVulkanNoTargetSpecified << std::endl;
                }
                else
                {
                    // Compile per-device.
                    for (const std::string& target : asics_)
                    {
                        // Compile for the specific target.
                        configPerDevice.asics.clear();
                        configPerDevice.asics.push_back(target);

                        // Now, compile the SPIR-V binaries.
                        if (status)
                        {
                            // Perform back-end compilation from a SPIR-V binary to ISA disassembly & statistics.
                            CompileSpvToIsaForDevice(configPerDevice, spv_files, target);
                        }
                    }

                    KcUtilsVulkan util(output_metadata_, physical_adapter_name_, log_callback_, kVulkanStageFileSuffix);
                    util.RunPostProcessingSteps(configPerDevice);
                }
            }
        }
    }

    return true;
}

bool KcCliCommanderVulkan::RunPostCompileSteps(const Config& config)
{
    bool ret = false;

    KcUtilsVulkan util(output_metadata_, physical_adapter_name_, log_callback_, kVulkanStageFileSuffix);

    if (!config.session_metadata_file.empty())
    {
        ret = util.GenerateSessionMetadata(config);
        if (!ret)
        {
            RgLog::stdOut << kStrErrorFailedToGenerateSessionMetdata << std::endl;
        }
    }

    if (!config.session_summary_file.empty())
    {
        ret = GenerateSessionSummary(config);
    }

    if (!config.should_retain_temp_files)
    {
        KcUtilsVulkan::DeleteTempFiles(temp_files_);
    }

    return ret;
}

bool KcCliCommanderVulkan::PrintAsicList(const Config& config)
{
    std::set<std::string> all_gpus, matched_devices;

    bool result = GetSupportedTargets(config, matched_devices, config.print_process_cmd_line);
    assert(result);

    result = result && KcUtils::PrintAsicList(matched_devices);

    return result;
}

bool KcCliCommanderVulkan::ListEntries(const Config& config, LoggingCallbackFunction)
{
    std::string prepro_text, err_msg;
    bool        ret = false;

    if (config.input_files.size() != 1)
    {
        RgLog::stdOut << kStrErrorSingleInputFileExpected << std::endl;
    }
    else
    {
        const std::string& file_path = config.input_files[0];
        bool               isHlsl    = (config.is_hlsl_input || DetectInputTypeByFileExt(file_path) == RgVulkanInputType::kHlsl);
        if (isHlsl)
        {
            // Pre-process the input file.
            beStatus status = beProgramBuilderVulkan::PreprocessSource(
                config, config.compiler_bin_path, config.input_files[0], true, config.print_process_cmd_line, prepro_text, err_msg);
            if (status != kBeStatusSuccess || prepro_text.empty())
            {
                RgLog::stdOut << kStrErrorVulkanPrepprocessFailed << config.input_files[0] << std::endl;
                if (!err_msg.empty())
                {
                    RgLog::stdOut << kStrErrorVulkanGlslangErrorMessage << std::endl << err_msg << std::endl;
                }
            }
            else
            {
                // Extract the function names from the preprocessed text and dump them to stdout.
                std::vector<std::string> func_names;
                kcHlslParser             parser(prepro_text);
                if (parser.GetFuncNames(func_names))
                {
                    for (const std::string& name : func_names)
                    {
                        RgLog::stdOut << name << std::endl;
                    }
                    ret = true;
                }
                else
                {
                    RgLog::stdOut << kStrErrorVulkanFailedToExtractHlslEntries << std::endl;
                }
            }
        }
        else
        {
            RgLog::stdOut << kStrErrorVulkanEntryDetectionWrongLanguage << std::endl;
        }
    }

    return ret;
}

bool KcCliCommanderVulkan::GetSupportedTargets(const Config& config, std::set<std::string>& targets, bool print_cmd /*= false*/)
{
    bool                  result = false;
    std::string           error_msg;
    std::set<std::string> vulkan_devices;
    targets.clear();

    // Forced fallback uses the offline compiler (amdllpc) which does not require the Vulkan driver.
    // Get the device list from DeviceInfo directly instead of querying through VulkanBackend.
    if (config.is_forced_fallback)
    {
        std::set<std::string> all_devices;
        result = BeProgramBuilderVkOffline::GetSupportedDevices(all_devices);
        if (result)
        {
            const auto& unsupported = BeProgramBuilderVkOffline::GetUnsupportedDevices();
            for (const auto& device : all_devices)
            {
                if (unsupported.find(device) == unsupported.end())
                {
                    targets.insert(device);
                }
            }
        }
        return result && !targets.empty();
    }

    beStatus status = beProgramBuilderVulkan::GetVulkanDriverTargetGPUs(config.loader_debug, config.icd_file, vulkan_devices, print_cmd, error_msg);
    result          = (status == kBeStatusSuccess);

    if (result && !vulkan_devices.empty())
    {
        std::vector<GDT_GfxCardInfo> card_list;
        std::set<std::string>        known_arch_names;

        // Get the list of known GPU architectures from DeviceInfo.
        if ((result = BeUtils::GetAllGraphicsCards(card_list, known_arch_names, true)) == true)
        {
            // Filter the Vulkan devices: keep only those devices that are present in the DeviceInfo.
            for (auto it = vulkan_devices.begin(); it != vulkan_devices.end();)
            {
                // Some device names are returned by Vulkan driver in non-standard form.
                // Try looking for corrected name in the map. If found, replace the device name
                // in the "vulkanDevices" set with the corrected name.
                auto corrected_name = std::find_if(kPalDeviceNameMapping.cbegin(),
                                                   kPalDeviceNameMapping.cend(),
                                                   [&](const std::pair<std::string, std::string>& device) { return (device.first == *it); });

                const std::string& device = (corrected_name == kPalDeviceNameMapping.end() ? *it : corrected_name->second);
                if (corrected_name != kPalDeviceNameMapping.end())
                {
                    vulkan_devices.insert(corrected_name->second);
                }

                it = (known_arch_names.find(device) == known_arch_names.end() || corrected_name != kPalDeviceNameMapping.end() ? vulkan_devices.erase(it)
                                                                                                                               : ++it);
            }
        }
    }
    else
    {
        RgLog::stdOut << kStrErrorVulkanFailedToGetTargets << std::endl;
        if (!error_msg.empty())
        {
            RgLog::stdOut << kStrErrorVulkanBackendErrorMessage << std::endl << error_msg << std::endl;
        }
    }

    targets = vulkan_devices;
    result  = !targets.empty();

    return result;
}

bool KcCliCommanderVulkan::GenerateVulkanVersionInfo(const Config& config, const std::string& filename, bool print_cmd /*= false*/)
{
    std::set<std::string> targets;

    // Get the list of supported GPUs for current mode.
    bool result = GetSupportedTargets(config, targets, print_cmd);
    assert(result);

    // Add the list of supported GPUs to the Version Info file.
    result = result && KcXmlWriter::AddVersionInfoGPUList(RgaMode::kModeVulkan, targets, filename);
    assert(result);

    return result;
}

bool KcCliCommanderVulkan::GenerateSystemVersionInfo(const Config& config, const std::string& filename, bool print_cmd)
{
    bool                             result = false;
    std::vector<BeVkPhysAdapterInfo> adapter_info;
    std::string                      error_msg;

    beStatus status = beProgramBuilderVulkan::GetPhysicalGPUs(config.icd_file, adapter_info, print_cmd, error_msg);
    if (status == kBeStatusSuccess)
    {
        result = KcXmlWriter::AddVersionInfoSystemData(adapter_info, filename);
        assert(result);
    }

    return result;
}

bool KcCliCommanderVulkan::InitRequestedAsicListVulkan(const Config& config)
{
    bool result               = false;
    bool use_physical_adapter = (config.asics.empty());

    std::set<std::string> vulkan_devices, matched_targets;

    // Get the list of supported target devices.
    result = GetSupportedTargets(config, vulkan_devices, config.print_process_cmd_line);
    if (!result)
    {
        RgLog::stdOut << kStrErrorCannotExtractSupportedDeviceList << std::endl;
    }
    else
    {
        if (use_physical_adapter)
        {
            std::string                      error_msg;
            std::vector<BeVkPhysAdapterInfo> physical_adapters;
            beStatus status = beProgramBuilderVulkan::GetPhysicalGPUs(config.icd_file, physical_adapters, config.print_process_cmd_line, error_msg);
            if (status == kBeStatusSuccess)
            {
                physical_adapter_name_ = physical_adapters[0].name;
            }
            else
            {
                RgLog::stdOut << kStrErrorVulkanFailedToGetAdapters << std::endl;
                result = false;
            }
        }
        else
        {
            if ((result = InitRequestedAsicList(config.asics, config.mode, vulkan_devices, matched_targets, false)) == true)
            {
                asics_ = matched_targets;
            }
        }
    }

    if (asics_.empty() && !use_physical_adapter)
    {
        RgLog::stdOut << kStrErrorVulkanDevicesNotSupported << [&]() {
            std::string s;
            for (auto& d : config.asics)
                s += (d + " ");
            return s;
        }() << std::endl;
    }

    return result;
}

bool KcCliCommanderVulkan::CompileSourceToSpv(const Config&          conf,
                                              const BePipelineFiles& glsl_files,
                                              const BePipelineFiles& hlsl_files,
                                              BePipelineFiles&       out_spv_files)
{
    bool            result = true;
    std::string     error_msg;
    BePipelineFiles src_files;

    for (int stage = 0; stage < BePipelineStage::kCount; stage++)
    {
        bool is_hlsl     = !hlsl_files[stage].empty();
        src_files[stage] = (is_hlsl ? hlsl_files[stage] : glsl_files[stage]);
        if (!src_files[stage].empty())
        {
            std::string msg = kStrInfoVulkanPrecompiling1 + kStrPipelineStageNamesFull[stage] + kStrInfoVulkanPrecompiling2;
            msg += ("(" + src_files[stage] + ")");
            msg += kStrInfoVulkanPrecompiling3;

            // Construct a name for temporary spv file.
            beStatus status = kBeStatusSuccess;
            if (KcUtils::ConstructOutFileName(
                    "", kVulkanStageFileSuffix[stage], kStrVulkanFileSuffixAllDevices, kStrVulkanSpirvFileExtension, out_spv_files[stage]))
            {
                temp_files_.push_back(out_spv_files[stage]);
            }
            else
            {
                status = kBeStatusVulkanConstructOutFileNameFailed;
            }

            // Notify the user about the front-end compilation.
            msg += (" (" + out_spv_files[stage] + ")");
            LogPreStep(msg);

            if (status == kBeStatusSuccess)
            {
                BePipelineStage pipeline_stage = static_cast<BePipelineStage>(stage);
                status = beProgramBuilderVulkan::CompileSrcToSpirvBinary(conf, src_files[stage], out_spv_files[stage], pipeline_stage, is_hlsl, error_msg);
            }

            // Check if output spv file has not been generated for some reason.
            if (status == kBeStatusSuccess && !KcUtils::FileNotEmpty(out_spv_files[stage]))
            {
                status = kBeStatusVulkanFrontendCompileFailed;
            }

            assert(status == kBeStatusSuccess);
            LogResult(status == kBeStatusSuccess);

            if (status != kBeStatusSuccess)
            {
                LogErrorStatus(status, error_msg);
                result = false;
                break;
            }
        }
    }

    // Store the input file names to the output metadata.
    if (result)
    {
        StoreInputFilesToOutputMD(src_files);
    }

    return result;
}

void KcCliCommanderVulkan::CompileSpvToIsaForDevice(const Config& config, const BePipelineFiles& spv_files, const std::string& device, bool is_physical_adapter)
{
    const std::string& device_suffix = (is_physical_adapter ? "" : device);
    LogPreStep(kStrInfoCompiling, device);
    BePipelineFiles       isa_files, stats_files;
    BeVkPipelineWaveSizes wave_sizes;
    wave_sizes.fill(beWaveSize::kWave64);
    BeVkPipelineShaderHashes shader_hashes;

    bool        result               = false;
    std::string isa_file_base_name   = config.isa_file;
    std::string stats_file_base_name = config.analysis_file;
    std::string bin_file_base_name   = config.binary_output_file;
    std::string bin_file_name, validation_filename, error_msg;
    beStatus    status = kBeStatusGeneralFailed;

    // Construct names for output files.
    result = ConstructVkOutputFileNames(
        config, bin_file_base_name, isa_file_base_name, stats_file_base_name, device_suffix, spv_files, bin_file_name, isa_files, stats_files);

    if (result && !config.vulkan_validation.empty())
    {
        // Construct name for Vulkan validation info output file.
        validation_filename = KcUtils::ConstructTempFileName(kStrVulkanTempValidationInfoFilename, kStrVulkanValidationInfoFileExtension);
        result              = !validation_filename.empty();
    }

    // A flag that indicates if we fell back to vk-spv-offline mode.
    bool is_vk_offline = false;

    if (result)
    {
        // If the Vulkan driver uses non-standard name for this device, convert it back to the driver format.
        auto corrected_device = std::find_if(
            kPalDeviceNameMapping.cbegin(), kPalDeviceNameMapping.cend(), [&](const std::pair<std::string, std::string>& d) { return (d.second == device); });

        const std::string& vulkan_device = (corrected_device == kPalDeviceNameMapping.end() ? device : corrected_device->first);

        // Remove ISA output files if they exist before attempting to compile.
        for (const std::string& out_filename : isa_files)
        {
            if (!out_filename.empty())
            {
                KcUtils::DeleteFile(out_filename);
            }
        }

        // Remove stats files if they exist before attempting to compile.
        for (const std::string& out_filename : stats_files)
        {
            if (!out_filename.empty())
            {
                KcUtils::DeleteFile(out_filename);
            }
        }

        if (!config.is_forced_fallback)
        {
            // Perform the compilation.
            status = beProgramBuilderVulkan::CompileSpirv(config.loader_debug,
                                                          spv_files,
                                                          isa_files,
                                                          stats_files,
                                                          bin_file_name,
                                                          config.pso,
                                                          config.icd_file,
                                                          validation_filename,
                                                          config.vulkan_validation,
                                                          (is_physical_adapter ? "" : vulkan_device),
                                                          config.print_process_cmd_line,
                                                          config.is_line_numbers_required,
                                                          config.compiler_bin_path,
                                                          wave_sizes,
                                                          shader_hashes,
                                                          error_msg);
        }

        if (status != kBeStatusSuccess)
        {
            if (!config.is_forced_fallback)
            {
                // Report the backend error.
                std::cout << std::endl << error_msg << std::endl;
                error_msg.clear();

                // Warn the user.
                std::cout << kStrWarningVulkanFallbackToVkOfflineMode << std::endl << std::endl;
                std::cout << kStrInfoVulkanFallingBackToOfflineMode << std::endl;
            }
            is_vk_offline = true;

            // Adjust the config file to the vk-spv-offline mode, and target only the current device.
            Config vk_offline_config = config;
            vk_offline_config.mode   = RgaMode::kModeVkOfflineSpv;
            vk_offline_config.input_files.clear();
            vk_offline_config.asics.clear();
            vk_offline_config.asics.push_back(device);

            // Adjust the configuration structure to reference the compiled SPIR-V binaries.
            vk_offline_config.vertex_shader          = spv_files[BePipelineStage::kVertex];
            vk_offline_config.tess_control_shader    = spv_files[BePipelineStage::kTessellationControl];
            vk_offline_config.tess_evaluation_shader = spv_files[BePipelineStage::kTessellationEvaluation];
            vk_offline_config.geometry_shader        = spv_files[BePipelineStage::kGeometry];
            vk_offline_config.fragment_shader        = spv_files[BePipelineStage::kFragment];
            vk_offline_config.compute_shader         = spv_files[BePipelineStage::kCompute];

            // Fallback to using vk-spv-offline.
            KcCLICommanderVkOffline commander;
            commander.RunCompileCommands(vk_offline_config, LoggingCallback);

            // Verify that the compilation succeeded.
            bool is_build_success = true;
            for (int stage = 0; stage < BePipelineStage::kCount; stage++)
            {
                if (!spv_files[stage].empty())
                {
                    if ((!vk_offline_config.isa_file.empty() && !KcUtils::FileNotEmpty(isa_files[stage])) ||
                        (!vk_offline_config.analysis_file.empty() && !KcUtils::FileNotEmpty(stats_files[stage])))
                    {
                        is_build_success = false;
                        break;
                    }
                }
            }

            // If the compilation succeeded - mark this as a success.
            if (is_build_success)
            {
                status = kBeStatusSuccess;
            }
        }

        if (!is_vk_offline && status == kBeStatusSuccess)
        {
            // Notify the user about shader merge if happened.
            if (RgaSharedUtils::IsNaviTarget(device) || RgaSharedUtils::IsVegaTarget(device))
            {
                bool is_first_msg = true;
                if (!spv_files[BePipelineStage::kGeometry].empty() && spv_files[BePipelineStage::kTessellationEvaluation].empty())
                {
                    if (BeUtils::IsFilesIdentical(isa_files[BePipelineStage::kVertex], isa_files[BePipelineStage::kGeometry]))
                    {
                        if (is_first_msg)
                        {
                            std::cout << std::endl;
                            is_first_msg = false;
                        }
                        std::cout << kStrInfoVulkanMergedShadersGeometryVertex << std::endl;
                    }
                    is_first_msg = true;
                }
                else if (!spv_files[BePipelineStage::kGeometry].empty() && !spv_files[BePipelineStage::kTessellationEvaluation].empty())
                {
                    if (BeUtils::IsFilesIdentical(isa_files[BePipelineStage::kTessellationEvaluation], isa_files[BePipelineStage::kGeometry]))
                    {
                        if (is_first_msg)
                        {
                            std::cout << std::endl;
                            is_first_msg = false;
                        }
                        std::cout << kStrInfoVulkanMergedShadersGeometryTessellationEvaluation << std::endl;
                    }
                }

                if (!spv_files[BePipelineStage::kTessellationControl].empty())
                {
                    if (BeUtils::IsFilesIdentical(isa_files[BePipelineStage::kVertex], isa_files[BePipelineStage::kTessellationControl]))
                    {
                        if (is_first_msg)
                        {
                            std::cout << std::endl;
                            is_first_msg = false;
                        }
                        std::cout << kStrInfoVulkanMergedShadersTessellationControlVertex << std::endl;
                    }
                }
            }

            status = KcUtilsVulkan::ConvertStats(isa_files, stats_files, config, device);
        }

        if (status == kBeStatusSuccess)
        {
            StoreOutputFilesToOutputMD(device, spv_files, isa_files, stats_files, wave_sizes, shader_hashes);
        }

        // If temporary ISA files are used, add their paths to the list of temporary files.
        if (!is_vk_offline && isa_file_base_name.empty())
        {
            std::copy_if(isa_files.cbegin(), isa_files.cend(), std::back_inserter(temp_files_), [&](const std::string& s) { return !s.empty(); });

            if (RgaSharedUtils::IsNavi3AndBeyond(device))
            {
                temp_files_.push_back(bin_file_name);
            }
        }
    }
    else
    {
        status = kBeStatusConstructIsaFileNameFailed;
    }

    // Only print the status messages if we did not fall back
    // to vk-spv-offline mode, since otherwise logging happens in that mode.
    if (!is_vk_offline)
    {
        LogResult(status == kBeStatusSuccess);
        LogErrorStatus(status, error_msg);
    }
}

bool KcCliCommanderVulkan::AssembleSpv(const Config& conf)
{
    std::string input_spv_txt_file, error_msg;
    if (conf.input_files.size() == 1)
    {
        input_spv_txt_file = conf.input_files[0];
    }
    else if (conf.input_files.empty())
    {
        // User did not provide output path.
        RgLog::stdOut << kStrErrorVulkanAssembleNoOutputFile << std::endl;
    }
    else
    {
        // User provided too many arguments.
        RgLog::stdOut << kStrErrorVulkanInvalidNumArgs << std::endl;
    }

    bool result = !input_spv_txt_file.empty() && !conf.spv_bin.empty();
    if (result)
    {
        LogPreStep(kStrInfoVulkanAssemblingSpirv + input_spv_txt_file);

        beStatus status = beProgramBuilderVulkan::AssembleSpv(conf.compiler_bin_path, input_spv_txt_file, conf.spv_bin, conf.print_process_cmd_line, error_msg);

        result = (status == kBeStatusSuccess);
        LogResult(result);

        if (status != kBeStatusSuccess)
        {
            RgLog::stdOut << kStrErrorVulkanFailedToAssembleSpirv << input_spv_txt_file << std::endl;

            if (!error_msg.empty())
            {
                RgLog::stdOut << kStrErrorVulkanSpirvAssemblerErrorMessage << std::endl << error_msg << std::endl;
            }
        }
    }

    return result;
}

bool KcCliCommanderVulkan::DisassembleSpv(const Config& conf)
{
    std::string error_msg;
    std::string input_spv_file, output_spv_dis_file;

    // If input file is empty, consider the argument of "--disassemble-spv" option as an input file and dump
    // disassembly text to the stdout.
    if (conf.input_files.empty())
    {
        input_spv_file = conf.spv_txt;
    }
    else
    {
        input_spv_file      = conf.input_files[0];
        output_spv_dis_file = conf.spv_txt;
    }

    bool result = !input_spv_file.empty();
    if (result)
    {
        LogPreStep(kStrInfoVulkanDisassemblingSpirv + input_spv_file);
        beStatus status =
            beProgramBuilderVulkan::DisassembleSpv(conf.compiler_bin_path, input_spv_file, output_spv_dis_file, conf.print_process_cmd_line, error_msg);

        result = (status == kBeStatusSuccess);
        LogResult(result);

        if (status != kBeStatusSuccess)
        {
            RgLog::stdOut << kStrErrorVulkanFailedToDisassembleSpirv << input_spv_file << std::endl;

            if (!error_msg.empty())
            {
                RgLog::stdOut << kStrErrorVulkanSpirvDisassemblerErrorMessage << std::endl << error_msg << std::endl;
            }
        }
    }

    return (result);
}

// Dump the SPIR-V info to the specified output stream (file or stdout).
static bool DumpSpvInfo(const std::multimap<spv::ExecutionModel, std::string>& entries, std::ostream& out_stream, const std::string& title)
{
    bool result = true;

    RgLog::stdOut << title << std::endl << std::endl;

    for (auto exec_model = entries.cbegin(); exec_model != entries.cend(); exec_model = entries.upper_bound(exec_model->first))
    {
        auto stage = PIPELINE_STAGE_FOR_SPV_EXEC_MODEL.find(exec_model->first);
        assert(stage != PIPELINE_STAGE_FOR_SPV_EXEC_MODEL.cend());
        if (stage != PIPELINE_STAGE_FOR_SPV_EXEC_MODEL.cend())
        {
            out_stream << kStrPipelineStageNames[stage->second] << ":";
            auto stage_entries = entries.equal_range(exec_model->first);
            for (auto entry = stage_entries.first; entry != stage_entries.second; entry++)
            {
                out_stream << " \"" << entry->second << "\"";
            }
            out_stream << std::endl;
        }
        else
        {
            RgLog::stdOut << kStrErrorVulkanNoPipelineStageForSpirvExecModel << std::endl;
            result = false;
            break;
        }
    }

    return result;
}

bool KcCliCommanderVulkan::ParseSpv(const Config& conf)
{
    spirv_cross::SmallVector<spirv_cross::EntryPoint> entries;
    std::string                                       input_spv_file, output_info_file;
    bool                                              result = false;

    // If input file is empty, consider the argument of "--parse-spv" option as an input file and dump
    // disassembly text to the stdout.
    if (conf.input_files.empty())
    {
        input_spv_file = conf.parsed_spv;
        result         = true;
    }
    else if (conf.input_files.size() == 1)
    {
        input_spv_file   = conf.input_files[0];
        output_info_file = conf.parsed_spv;
        result           = true;
    }
    else
    {
        RgLog::stdOut << kStrErrorSingleInputFileExpected << std::endl;
    }

    if (result)
    {
        if ((result = IsSpvBinFile(input_spv_file)) == true)
        {
            RgLog::stdOut << kStrInfoVulkanParsingSpirv << input_spv_file << "... ";
            result = ExtractSpvEntries(input_spv_file, entries);
            RgLog::stdOut << (result ? kStrInfoSuccess : kStrInfoFailed) << std::endl << std::endl;
        }
        else
        {
            RgLog::stdOut << kStrErrorVulkanFileIsNotSpirvBinary << input_spv_file << std::endl;
        }
    }

    if (result)
    {
        std::multimap<spv::ExecutionModel, std::string> entry_map;

        // Classify entries by shader stage (execution model).
        for (const spirv_cross::EntryPoint& entry : entries)
        {
            entry_map.insert({entry.execution_model, entry.name});
        }

        if (output_info_file.empty())
        {
            result = DumpSpvInfo(entry_map, std::cout, kStrVulkanSpirvInfo);
        }
        else
        {
            std::ofstream out_file(output_info_file);
            if (out_file.good())
            {
                const std::string title = kStrVulkanSpirvInfoSavedToFile + output_info_file;
                result                  = DumpSpvInfo(entry_map, out_file, title);
            }
            else
            {
                std::cerr << kStrErrorCannotOpenFileForWriteA << output_info_file << kStrErrorCannotOpenFileForWriteB << std::endl;
                result = false;
            }
        }
    }

    return result;
}

bool KcCliCommanderVulkan::AssembleSpvTxtInputFiles(const Config& config, const BePipelineFiles& spv_txt_files, BePipelineFiles& out_spv_files)
{
    bool        result = true;
    std::string error_msg;

    for (int stage = 0; stage < BePipelineStage::kCount; stage++)
    {
        if (!spv_txt_files[stage].empty())
        {
            LogPreStep(kStrInfoVulkanPrecompiling1 + kStrPipelineStageNames[stage] + kStrInfoVulkanPrecompiling2);

            // Construct a name for temporary spv file.
            result = KcUtils::ConstructOutFileName("", kVulkanStageFileSuffix[stage], "", kStrVulkanSpirvFileExtension, out_spv_files[stage]);

            if (result)
            {
                beStatus status = beProgramBuilderVulkan::AssembleSpv(
                    config.compiler_bin_path, spv_txt_files[stage], out_spv_files[stage], config.print_process_cmd_line, error_msg);
                LogResult(status == kBeStatusSuccess);

                if (status != kBeStatusSuccess)
                {
                    result = false;
                    RgLog::stdOut << kStrErrorVulkanFailedToAssembleSpirv << spv_txt_files[stage] << std::endl;

                    if (!error_msg.empty())
                    {
                        RgLog::stdOut << kStrErrorVulkanSpirvAssemblerErrorMessage << std::endl << error_msg << std::endl;
                        error_msg.clear();
                    }
                }

                temp_files_.push_back(out_spv_files[stage]);
            }
            else
            {
                break;
            }
        }
    }

    // Store the input file names to the output metadata.
    if (result)
    {
        StoreInputFilesToOutputMD(spv_txt_files);
    }

    return result;
}

void KcCliCommanderVulkan::StoreInputFilesToOutputMD(const BePipelineFiles& input_files)
{
    for (const std::string& device : asics_)
    {
        // If the output metadata for "device" does not exist, create a new node.
        // Otherwise, just add new input files to the existing node.
        if (output_metadata_.find(device) == output_metadata_.end())
        {
            RgVkOutputMetadata out_md;
            for (int stage = 0; stage < BePipelineStage::kCount; stage++)
            {
                RgOutputFiles out_files;
                out_files.device     = device;
                out_files.entry_type = beProgramBuilderBinary::GetEntryType(beProgramBuilderBinary::ApiEnum::kVulkan, stage);
                out_files.input_file = input_files[stage];
                out_md[stage]        = out_files;
            }

            output_metadata_[device] = out_md;
        }
        else
        {
            for (int stage = 0; stage < BePipelineStage::kCount; stage++)
            {
                RgOutputFiles& out_files = output_metadata_[device][stage];
                if (!input_files[stage].empty())
                {
                    assert(out_files.input_file.empty());
                    out_files.input_file = input_files[stage];
                }
            }
        }
    }
}

void KcCliCommanderVulkan::StoreOutputFilesToOutputMD(const std::string&              device,
                                                      const BePipelineFiles&          spv_files,
                                                      const BePipelineFiles&          isa_files,
                                                      const BePipelineFiles&          stats_files,
                                                      const BeVkPipelineWaveSizes&    wave_sizes,
                                                      const BeVkPipelineShaderHashes& shader_hashes)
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
        if (!spv_files[stage].empty())
        {
            // If the "input file" in the metadata for this stage is non-empty, keep it there (it's the path to the
            // GLSL/HLSL/spv-text file that was pre-compiled to a temporary SPIR-V binary file).
            // If it's empty, store the spv file path as an "input file".
            RgOutputFiles& stage_md = device_md[stage];
            if (stage_md.input_file.empty())
            {
                stage_md.input_file = spv_files[stage];
                stage_md.entry_type = beProgramBuilderBinary::GetEntryType(beProgramBuilderBinary::ApiEnum::kVulkan, stage);
                stage_md.device     = device;
            }
            stage_md.isa_file        = isa_files[stage];
            stage_md.stats_file      = stats_files[stage];
            stage_md.wave_size       = wave_sizes[stage];
            stage_md.api_shader_hash = shader_hashes[stage];
        }
    }
}

bool KcCliCommanderVulkan::GenerateSessionSummary(const Config& config)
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
            result.output_.api_ = kStrRgaModeVulkan;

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
                result.inputs_.inputs_ = config.input_files;
            }
            if (!config.pso.empty())
            {
                result.inputs_.inputs_.push_back(config.pso);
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
