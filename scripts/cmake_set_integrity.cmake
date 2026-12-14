# Best-effort post-build step: label SbulkLens.exe as Medium integrity so that opening
# files/folders in Explorer works even if the build directory inherits a Low Mandatory
# Label from a sandboxed workspace. This must never fail the build: if CMake itself is
# running from a Low-integrity sandbox, icacls cannot raise the label; the exe still builds
# (build.ps1 performs the same step from a normal PowerShell process).
if(NOT DEFINED EXE OR EXE STREQUAL "")
    return()
endif()
find_program(SBULKLENS_ICACLS NAMES icacls icacls.exe)
if(NOT SBULKLENS_ICACLS)
    message(STATUS "icacls not found; skipping Medium integrity label on SbulkLens.exe")
    return()
endif()
execute_process(COMMAND "${SBULKLENS_ICACLS}" "${EXE}" /setintegritylevel Medium
                RESULT_VARIABLE _sr_result OUTPUT_QUIET ERROR_QUIET)
get_filename_component(_sr_exe_dir "${EXE}" DIRECTORY)
execute_process(COMMAND "${SBULKLENS_ICACLS}" "${_sr_exe_dir}" /setintegritylevel "(OI)(CI)Medium"
                RESULT_VARIABLE _sr_dir_result OUTPUT_QUIET ERROR_QUIET)
if(_sr_result EQUAL 0)
    message(STATUS "Set Medium integrity label on ${EXE}")
else()
    message(WARNING "Could not set Medium integrity label on ${EXE} (icacls result ${_sr_result}). "
                    "If opening files/folders in Explorer fails, run in a normal PowerShell: "
                    "icacls \"${EXE}\" /setintegritylevel Medium")
endif()
if(NOT _sr_dir_result EQUAL 0)
    message(WARNING "Could not set Medium integrity label on directory ${_sr_exe_dir} (icacls result ${_sr_dir_result}). "
                    "Dragging files from this folder to the Desktop may show a security confirmation.")
endif()
