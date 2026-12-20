#ifndef UI_HPP
#define UI_HPP

#ifdef __cplusplus
extern "C" {
#endif

void ui_run(void);
void ui_show_format_success(void);
/* 1 = formatted, 0 = format failed, 2 = user cancelled. */
int ui_confirm_filesystem_format(void);
/* Shown after boot when some payload files could not be copied from the
 * boot CD; lists the failed steps and waits for a key. */
void ui_show_install_report(const char *report);

#ifdef __cplusplus
}
#endif

#endif
