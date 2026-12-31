/* view.h - shared by the C++ files of the Sensus build. */
#pragma once
#include "qt_min.h"
#include "unit.h"

inline void *operator new(unsigned int, void *p) { return p; }

extern const QMetaObject *const qobject_meta_import __asm__("__imp_?staticMetaObject@QObject@@2UQMetaObject@@B");
extern "C" wchar_t g_base[260];

class VUShell;
VUShell *shell_start(QQuickView *view);
void shell_qml_loaded(VUShell *shell);
