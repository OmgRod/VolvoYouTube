/* main.cpp - VolvoYouTube for IHU 3.2, started by QtArbiter from the tile. */
#include "view.h"
#include "args.h"
#include "settings.h"
#include "app.h"

void operator delete(void *) noexcept {}
void operator delete(void *, unsigned int) noexcept {}

wchar_t g_base[260];
extern "C" {
const wchar_t *g_data;
const wchar_t *g_app;
}

static QString qs(const wchar_t *s) { return QString::fromWCharArray((const ushort_t *)s, (int)ihu_wcslen(s)); }
static void on_qt_message(QtMsgType type, const QMessageLogContext &, const QString &text)
{
  char buf[600];
  int i = 0;
  const ushort_t *u = text.utf16();
  for (; u && u[i] && i < 599; i++) buf[i] = (char)(u[i] < 128 ? u[i] : '?');
  buf[i] = 0;
  LOG("[qt %d] %s", (int)type, buf);
}

extern "C" int ihu_main(void)
{
  static prog_args args;
  static wchar_t data[320], appbuf[320];
  wchar_t dir[260], path[400], qdir[340];
  int n = (int)GetModuleFileNameW(0, dir, 260);
  while (n > 0 && dir[n - 1] != L'\\') n--;
  dir[n] = 0;                                              /* ...\0x000000E2\app\ */
  {
    int b = n - 1;
    while (b > 0 && dir[b - 1] != L'\\') b--;
    for (int i = 0; i < b && i < 259; i++) g_base[i] = dir[i];
    wsprintfW(path, L"%sdata", g_base);
    CreateDirectoryW(path, 0);
    wsprintfW(data, L"%sdata\\", g_base);
    g_data = data;
    wsprintfW(appbuf, L"%s", dir);
    g_app = appbuf;
    wsprintfW(path, L"%sdata\\cache", g_base);
    CreateDirectoryW(path, 0);
  }
  log_start();
  args_get(&args);
  {
    char dir_a[260];
    int i = 0;
    for (; dir[i] && i < 259; i++) dir_a[i] = (char)(dir[i] < 128 ? dir[i] : '?');
    dir_a[i] = 0;
    LOG("[view] VolvoYouTube %s in %s, %d arguments", VU_CLIENT_VERSION, dir_a, args.argc - 1);
  }
  settings_load();

  wsprintfW(qdir, L"%sqml", dir);
  wsprintfW(path, L"%s\\main.qml", qdir);
  qInstallMessageHandler(on_qt_message);
  new (ihu_alloc(2048)) QGuiApplication(args.argc, args.argv, 0x050100);
  QQuickView *view = new (ihu_alloc(2048)) QQuickView(0);
  LOG("[view] Qt is up");
  view->setResizeMode(QQuickView::SizeRootObjectToView);
  {
    QSurfaceFormat f = view->window()->requestedFormat();
    f.setSamples(0);
    view->window()->setFormat(f);
    view->window()->resize(768, 1024);
    view->quickWindow()->setColor(QColor(Qt::transparent));
    view->quickWindow()->setClearBeforeRendering(true);
  }
  VUShell *shell = shell_start(view);
  view->setSource(QUrl::fromLocalFile(qs(path)));
  if (!view->rootObject()) {
    LOGE("[view] main.qml cannot be loaded: the rescue page instead");
    wsprintfW(path, L"%s\\Rescue.qml", qdir);
    view->setSource(QUrl::fromLocalFile(qs(path)));
  }
  shell_qml_loaded(shell);
  app_start();
  LOG("[view] entering the event loop");
  int rc = QGuiApplication::exec();
  LOG("[view] exit %d", rc);
  app_stop();
  log_flush();
  return rc;
}
