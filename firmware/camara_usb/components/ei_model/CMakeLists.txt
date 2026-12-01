# Modelo de Edge Impulse (C++ library) como componente de ESP-IDF.
set(EI edge-impulse-sdk)
file(GLOB_RECURSE TF_SRCS ${CMAKE_CURRENT_LIST_DIR}/${EI}/tensorflow/*.cc ${CMAKE_CURRENT_LIST_DIR}/${EI}/tensorflow/*.cpp ${CMAKE_CURRENT_LIST_DIR}/${EI}/tensorflow/*.c)
file(GLOB DSP_SRCS ${CMAKE_CURRENT_LIST_DIR}/${EI}/dsp/*.cpp
                   ${CMAKE_CURRENT_LIST_DIR}/${EI}/dsp/kissfft/*.cpp
                   ${CMAKE_CURRENT_LIST_DIR}/${EI}/dsp/dct/*.cpp)
file(GLOB CLS_SRCS ${CMAKE_CURRENT_LIST_DIR}/${EI}/classifier/*.cpp)
file(GLOB PORT_SRCS ${CMAKE_CURRENT_LIST_DIR}/${EI}/porting/espressif/*.cpp)
file(GLOB_RECURSE MODEL_SRCS ${CMAKE_CURRENT_LIST_DIR}/tflite-model/*.cpp)

idf_component_register(
    SRCS ${TF_SRCS} ${DSP_SRCS} ${CLS_SRCS} ${PORT_SRCS} ${MODEL_SRCS} "ei_infer.cpp"
    INCLUDE_DIRS "." "include"
    PRIV_INCLUDE_DIRS "${EI}" "${EI}/third_party/flatbuffers/include" "${EI}/third_party/gemmlowp" "${EI}/third_party/ruy"
    REQUIRES esp_timer heap freertos)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    EI_PORTING_ESPRESSIF=1
    EI_CLASSIFIER_TFLITE_ENABLE_ESP_NN=0
    TF_LITE_STATIC_MEMORY
    EIDSP_USE_CMSIS_DSP=0
    EIDSP_USE_ESP_DSP=0
    EI_CLASSIFIER_TFLITE_ENABLE_CMSIS_NN=0)
target_compile_options(${COMPONENT_LIB} PRIVATE -w -O2 -Wno-error)
