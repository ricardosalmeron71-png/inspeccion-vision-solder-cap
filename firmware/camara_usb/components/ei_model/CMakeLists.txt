# Modelo de Edge Impulse (C++ library) como componente de ESP-IDF.
set(EI edge-impulse-sdk)
file(GLOB_RECURSE TF_SRCS ${CMAKE_CURRENT_LIST_DIR}/${EI}/tensorflow/*.cc ${CMAKE_CURRENT_LIST_DIR}/${EI}/tensorflow/*.cpp ${CMAKE_CURRENT_LIST_DIR}/${EI}/tensorflow/*.c)
file(GLOB DSP_SRCS ${CMAKE_CURRENT_LIST_DIR}/${EI}/dsp/*.cpp
                   ${CMAKE_CURRENT_LIST_DIR}/${EI}/dsp/kissfft/*.cpp
                   ${CMAKE_CURRENT_LIST_DIR}/${EI}/dsp/dct/*.cpp)
file(GLOB CLS_SRCS ${CMAKE_CURRENT_LIST_DIR}/${EI}/classifier/*.cpp)
file(GLOB PORT_SRCS ${CMAKE_CURRENT_LIST_DIR}/${EI}/porting/espressif/*.cpp)
set(NN ${CMAKE_CURRENT_LIST_DIR}/${EI}/porting/espressif/ESP-NN/src)
set(NN_SRCS ${NN}/activation_functions/esp_nn_relu_ansi.c ${NN}/basic_math/esp_nn_add_ansi.c ${NN}/basic_math/esp_nn_mul_ansi.c
    ${NN}/convolution/esp_nn_conv_ansi.c ${NN}/convolution/esp_nn_conv_opt.c ${NN}/convolution/esp_nn_depthwise_conv_ansi.c
    ${NN}/convolution/esp_nn_depthwise_conv_opt.c ${NN}/fully_connected/esp_nn_fully_connected_ansi.c
    ${NN}/softmax/esp_nn_softmax_ansi.c ${NN}/softmax/esp_nn_softmax_opt.c ${NN}/pooling/esp_nn_avg_pool_ansi.c
    ${NN}/pooling/esp_nn_max_pool_ansi.c)
file(GLOB_RECURSE MODEL_SRCS ${CMAKE_CURRENT_LIST_DIR}/tflite-model/*.cpp)

idf_component_register(
    SRCS ${TF_SRCS} ${DSP_SRCS} ${CLS_SRCS} ${PORT_SRCS} ${MODEL_SRCS} ${NN_SRCS} "ei_infer.cpp"
    INCLUDE_DIRS "." "include"
    PRIV_INCLUDE_DIRS "${EI}" "${EI}/third_party/flatbuffers/include" "${EI}/third_party/gemmlowp" "${EI}/third_party/ruy" "${EI}/porting/espressif/ESP-NN/include" "${EI}/porting/espressif/ESP-NN/src/common"
    REQUIRES esp_timer heap freertos)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    EI_PORTING_ESPRESSIF=1
    EI_CLASSIFIER_TFLITE_ENABLE_ESP_NN=1
    ESP_NN_FORCE_GENERIC=1   # kernels C optimizados (los de ensamblador P4 daban resultados erróneos)
    CONFIG_IDF_TARGET_ESP32P4=1
    TF_LITE_STATIC_MEMORY
    EIDSP_USE_CMSIS_DSP=0
    EIDSP_USE_ESP_DSP=0
    EI_CLASSIFIER_TFLITE_ENABLE_CMSIS_NN=0)
target_compile_options(${COMPONENT_LIB} PRIVATE -w -O2 -Wno-error)
