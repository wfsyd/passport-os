// Screen pages: "Frequencies" and "4G cells". Drawn between captures only (the SPI bus is quiet then).
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void ui_redraw(void);
void ui_message(const char *line1, const char *line2);
void ui_toggle_page(void);
#ifdef __cplusplus
}
#endif
