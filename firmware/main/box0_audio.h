#pragma once
#include <stdbool.h>

/* 初始化静音状态；调试禁声构建不创建音频任务或初始化音频总线。 */
void box0_audio_init(void);
/* 非阻塞提交一次短提示；静音或调试禁声时直接忽略。 */
void box0_audio_notify(void);
/* 长按中键切换用户静音设置，返回最终静音状态；调试锁不允许解除。 */
bool box0_audio_toggle_mute(void);
/* 供屏幕显示实际状态，区分用户静音与构建时禁声。 */
bool box0_audio_is_debug_locked(void);

/* 已读或解决后取消当前及排队的提示，不改变用户静音偏好。 */
void box0_audio_cancel(void);
