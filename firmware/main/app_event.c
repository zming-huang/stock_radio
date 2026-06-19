#include "app_event.h"

#include <esp_log.h>

#define TAG "AppEvent"

ESP_EVENT_DEFINE_BASE(APP_EVENTS);

esp_err_t app_event_init(void) {
    esp_err_t ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Failed to create event loop: %s", esp_err_to_name(ret));
        return ret;
    }
    ESP_LOGI(TAG, "Event loop initialized");
    return ESP_OK;
}

esp_err_t app_event_post(app_event_id_t event_id, void *data, size_t data_size) {
    return esp_event_post(APP_EVENTS, event_id, data, data_size, portMAX_DELAY);
}

esp_err_t app_event_register(app_event_id_t event_id,
                              esp_event_handler_t handler,
                              void *args) {
    return esp_event_handler_register(APP_EVENTS, event_id, handler, args);
}

esp_err_t app_event_unregister(app_event_id_t event_id,
                                esp_event_handler_t handler) {
    return esp_event_handler_unregister(APP_EVENTS, event_id, handler);
}
