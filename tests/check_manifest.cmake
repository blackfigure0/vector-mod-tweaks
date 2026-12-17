cmake_minimum_required(VERSION 3.24)
execute_process(COMMAND "${SETTINGS_TEST}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${SETTINGS_TEST}" --manifest-settings
    OUTPUT_VARIABLE descriptor_settings COMMAND_ERROR_IS_FATAL ANY)
file(READ "${MANIFEST}" manifest)
string(JSON manifest_settings GET "${manifest}" settings)
string(JSON matches EQUAL "${manifest_settings}" "${descriptor_settings}")
if(NOT matches)
    message(FATAL_ERROR "Tweaks settings in mod.json differ from the descriptors.
Manifest: ${manifest_settings}
Descriptors: ${descriptor_settings}")
endif()