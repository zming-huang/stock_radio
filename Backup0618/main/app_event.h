#ifndef APP_EVENT_H
#define APP_EVENT_H

#include <esp_err.h>
#include <esp_event.h>
#include "user_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Application event base */
ESP_EVENT_DECLARE_BASE(APP_EVENTS);

/**
 * @brief Initialize the application event loop
 * 
 * Creates the default event loop and registers base handlers.
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_event_init(void);

/**
 * @brief Post an application event
 * 
 * @param event_id Event ID (from app_event_id_t)
 * @param data Optional data pointer (can be NULL)
 * @param data_size Size of data in bytes
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_event_post(app_event_id_t event_id, void *data, size_t data_size);

/**
 * @brief Register an event handler for application events
 * 
 * @param event_id Event ID to handle (or ESP_EVENT_ANY_ID for all)
 * @param handler Handler function
 * @param args Optional user context
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_event_register(app_event_id_t event_id,
                              esp_event_handler_t handler,
                              void *args);

/**
 * @brief Unregister an event handler
 * 
 * @param event_id Event ID
 * @param handler Handler function to unregister
 * @return esp_err_t ESP_OK on success
 */
esp_err_t app_event_unregister(app_event_id_t event_id,
                                esp_event_handler_t handler);

#ifdef __cplusplus
}
#endif

#endif /* APP_EVENT_H */
