#include "ei_infer.h"
#include "edge-impulse-sdk/classifier/ei_run_classifier.h"
#include "esp_timer.h"

static const uint32_t *s_img = nullptr;

static int get_data(size_t offset, size_t length, float *out)
{
    for (size_t i = 0; i < length; i++) {
        out[i] = (float)s_img[offset + i];
    }
    return 0;
}

extern "C" int ei_label_count(void) { return EI_CLASSIFIER_LABEL_COUNT; }
extern "C" const char *ei_label(int i)
{
    if (i < 0 || i >= EI_CLASSIFIER_LABEL_COUNT) return "";
    return ei_classifier_inferencing_categories[i];
}

extern "C" int ei_classify_rgb888(const uint32_t *img, float *conf, int *ms)
{
    s_img = img;
    signal_t signal;
    signal.total_length = EI_CLASSIFIER_INPUT_WIDTH * EI_CLASSIFIER_INPUT_HEIGHT;
    signal.get_data = &get_data;
    ei_impulse_result_t result = {};
    int64_t t0 = esp_timer_get_time();
    EI_IMPULSE_ERROR err = run_classifier(&signal, &result, false);
    if (ms) *ms = (int)((esp_timer_get_time() - t0) / 1000);
    if (err != EI_IMPULSE_OK) return -1;
    int best = 0;
    for (int i = 1; i < EI_CLASSIFIER_LABEL_COUNT; i++) {
        if (result.classification[i].value > result.classification[best].value) best = i;
    }
    if (conf) *conf = result.classification[best].value;
    return best;
}
