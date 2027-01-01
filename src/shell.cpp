/* shell.cpp - HMI handshake and the bridge between QML and the worker.
 * Same hand-written meta-object pattern as the reference app (no moc). */
#include "view.h"
#include "app.h"

/* ---- meta-object of VUShell (4 slots: onWill, onDid, onCommand, onFrame) ---- */
enum { SHELL_NAMES = 6, SHELL_SLOTS = 4 };

static const struct {
  QByteArrayData data[SHELL_NAMES];
  char chars[40];
} shell_strings = {
  {
    { -1, 7, 0, (SHELL_NAMES - 0) * 16 + 0 },      /* 0 "VUShell" */
    { -1, 6, 0, (SHELL_NAMES - 1) * 16 + 8 },      /* 1 "onWill" */
    { -1, 0, 0, (SHELL_NAMES - 2) * 16 + 15 },     /* 2 "" */
    { -1, 5, 0, (SHELL_NAMES - 3) * 16 + 16 },     /* 3 "onDid" */
    { -1, 9, 0, (SHELL_NAMES - 4) * 16 + 22 },     /* 4 "onCommand" */
    { -1, 7, 0, (SHELL_NAMES - 5) * 16 + 32 }      /* 5 "onFrame" */
  },
  "VUShell\0onWill\0\0onDid\0onCommand\0onFrame"
};

static const unsigned shell_data[] = {
  7,        /* revision */
  0,        /* class name */
  0, 0,     /* class info */
  SHELL_SLOTS, 14,    /* methods: count, offset */
  0, 0,     /* properties */
  0, 0,     /* enums */
  0, 0,     /* constructors */
  0,        /* flags */
  0,        /* signal count */
  /* slots: name, argc, parameters, tag, flags (public slot) */
  1, 0, 34, 2, 0x0a,
  3, 0, 35, 2, 0x0a,
  4, 0, 36, 2, 0x0a,
  5, 0, 37, 2, 0x0a,
  /* parameters: return type only (void) */
  43, 43, 43, 43,
  0
};

class VUShell;
static void shell_static_metacall(QObject *o, QMetaObject::Call c, int id, void **a);
static QMetaObject shell_meta = { { 0, &shell_strings, shell_data, shell_static_metacall, 0, 0 } };

typedef void (*register_fn)(void *ui, void *name, void *spoken, void *picture, int slider, unsigned, unsigned, unsigned, int);
static register_fn register_app;
static wchar_t tile_picture[340];

static void put_text(void *at, const wchar_t *s) { new (at) QString(QString::fromWCharArray((const ushort_t *)s, (int)ihu_wcslen(s))); }

static void describe(QIVIBuiltInSystemUI *ui, bool collapsed)
{
  void *text[3];
  if (!register_app) return;
  put_text(&text[0], collapsed ? L"VolvoYouTube" : L"");
  put_text(&text[1], L"");
  put_text(&text[2], collapsed ? tile_picture : L"");
  register_app(ui, &text[0], &text[1], &text[2], 0, 0, 0, 0, 0);
}

static bool same(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }

class VUShell : public QObject {
public:
  QQuickView *const view;
  VUShell(QQuickView *v, QIVIBuiltInSystemUI *ui)
    : QObject(0), view(v), sysui(ui), timer(0), ticks(0), changing(false), allowed(false), loaded(false),
      frames(0), blank(0), described(0), beats(0) { memset(&last, 0, sizeof last); }

  const QMetaObject *metaObject() const override { return &shell_meta; }
  void *qt_metacast(const char *name) override { return name && same(name, "VUShell") ? this : QObject::qt_metacast(name); }
  int qt_metacall(QMetaObject::Call c, int id, void **a) override
  {
    id = QObject::qt_metacall(c, id, a);
    if (id < 0) return id;
    if (c == QMetaObject::InvokeMetaMethod) {
      if (id < SHELL_SLOTS) shell_static_metacall(this, c, id, a);
      id -= SHELL_SLOTS;
    }
    return id;
  }

  QObject *root() { return reinterpret_cast<QObject *>(view->rootObject()); }
  void set(const char *name, int v) { if (root()) root()->setProperty(name, QVariant(v)); }
  void set(const char *name, const char *utf8)
  {
    static wchar_t w[49152];
    if (!root()) return;
    if (!utf8) utf8 = "";
    int n = MultiByteToWideChar(65001, 0, utf8, -1, w, 49152);
    if (n <= 0) for (n = 0; n < 49151 && (w[n] = (wchar_t)(unsigned char)utf8[n]); n++) ;
    else n--;
    QString q = QString::fromWCharArray((const ushort_t *)w, n);
    root()->setProperty(name, QVariant(q));
  }
  /* Read a string property that QML edited (server, user, password, search). */
  void get(const char *name, char *out, int cap)
  {
    int n = 0;
    out[0] = 0;
    if (!root()) return;
    QVariant v = root()->property(name);
    QString s = v.toString();
    const ushort_t *u = s.utf16();
    if (!u) return;
    for (; *u && n < cap - 1; u++) {
      unsigned c = *u;
      if (c < 0x80) out[n++] = (char)c;
      else if (c < 0x800) {
        if (n + 1 >= cap - 1) break;
        out[n++] = (char)(0xC0 | (c >> 6)); out[n++] = (char)(0x80 | (c & 0x3F));
      } else {
        if (n + 2 >= cap - 1) break;
        out[n++] = (char)(0xE0 | (c >> 12)); out[n++] = (char)(0x80 | ((c >> 6) & 0x3F)); out[n++] = (char)(0x80 | (c & 0x3F));
      }
    }
    out[n] = 0;
  }

  void onWill()
  {
    LOG("[view] notifyWillSetWidgetState");
    changing = true;
    described = 0;
    watch();
    sysui->reportWillSetWidgetStateCompleted(QIVIBuiltInSystemUI::PausingResultNoCapture);
  }
  void onDid()
  {
    LOG("[view] notifyDidSetWidgetState");
    changing = false;
    applyLayout();
    sysui->reportDidSetWidgetStateCompleted(QIVIBuiltInSystemUI::DrawingResultFirstDrawCompleted);
    watch();
  }
  void onFrame() { if (!frames++) LOG("[view] first frame drawn"); }
  void onCommand()
  {
    int what = 0, value = 0;
    char server[300], user[128], pass[128], search[256], cmdtext[256];
    if (!root()) return;
    what = root()->property("cmdWhat").toInt(0);
    value = root()->property("cmdValue").toInt(0);
    get("serverText", server, sizeof server);
    get("userText", user, sizeof user);
    get("passText", pass, sizeof pass);
    get("searchText", search, sizeof search);
    get("cmdText", cmdtext, sizeof cmdtext);
    LOG("[view] command %d value %d", what, value);
    app_submit(what, value, server, user, pass, cmdtext[0] ? cmdtext : search);
    push(false);
  }

  void start()
  {
    loaded = true;
    beats = 0;
    beat = startTimer(250, Qt::CoarseTimer);
    if (!sysui) {
      last.x = 0; last.y = 0; last.width = 768; last.height = 1024; last.layoutState = 4;
      place();
      render(true);
    } else {
      applyLayout();
      watch();
    }
    push(true);
  }

  void applyLayout()
  {
    if (!sysui) return;
    SystemUI_LayoutInfo l = sysui->getWidgetAttribute();
    int now = l.layoutState == 2 ? 1 : 2;
    if (described != now) { described = now; describe(sysui, now == 1); }
    if (changing && l.layoutState != 3 && l.layoutState != 4) return;
    if (l.x != last.x || l.y != last.y || l.width != last.width || l.height != last.height ||
        l.secondaryY != last.secondaryY || l.layoutState != last.layoutState) {
      last = l;
      LOG("[view] layout x=%d y=%d w=%d h=%d touch=%d,%d state=%u", l.x, l.y, l.width, l.height,
          l.secondaryX, l.secondaryY, l.layoutState);
      place();
    }
    render(l.layoutState == 3 || l.layoutState == 4);
  }

  void place()
  {
    int top = last.layoutState == 3 && last.secondaryY > last.y && last.secondaryY < last.y + last.height - 100
              ? last.secondaryY : last.y;
    set("safeX", last.x); set("safeY", last.y); set("safeWidth", last.width);
    set("safeHeight", last.height); set("freeY", top); set("layoutState", (int)last.layoutState);
    if (last.width > 0 && last.height > 0) { set("rootWidth", last.width); set("rootHeight", last.height); }
  }

  void render(bool on)
  {
    if (on == allowed || (on && !loaded)) return;
    allowed = on;
    LOG("[view] window %s", on ? "shown" : "hidden");
    if (!on) { view->window()->hide(); return; }
    view->window()->show();
    view->window()->requestActivate();
  }

  void push(bool force)
  {
    static app_view v;
    app_view_copy(&v);
    if (force || lastView.screen != v.screen) set("screen", v.screen);
    if (force || lastView.connected != v.connected) set("connected", v.connected);
    if (force || lastView.playing != v.playing) set("playing", v.playing);
    if (force || lastView.paused != v.paused) set("paused", v.paused);
    if (force || !same(lastView.status, v.status)) set("statusText", v.status);
    if (force || !same(lastView.warning, v.warning)) set("warningText", v.warning);
    if (force || !same(lastView.server, v.server)) set("serverText", v.server);
    if (force || !same(lastView.username, v.username)) set("userText", v.username);
    if (force || !same(lastView.home_json, v.home_json)) set("homeJson", v.home_json);
    if (force || !same(lastView.detail_json, v.detail_json)) set("detailJson", v.detail_json);
    if (force || !same(lastView.player_json, v.player_json)) set("playerJson", v.player_json);
    if (force || !same(lastView.settings_json, v.settings_json)) set("settingsJson", v.settings_json);
    if (force || !same(lastView.cover_url, v.cover_url)) set("coverUrl", v.cover_url);
    if (force || !same(lastView.log_text, v.log_text)) set("logText", v.log_text);
    lastView = v;
  }

  void watch()
  {
    ticks = 24;
    if (!timer) timer = startTimer(250, Qt::CoarseTimer);
  }

protected:
  void timerEvent(QTimerEvent *e) override
  {
    if (e->timerId() == beat) {
      net_main_poll();
      if (++beats % 4 == 0 && !timer) applyLayout();
      push(false);
      return;
    }
    applyLayout();
    if (allowed && !frames && ++blank % 8 == 0) {
      LOG("[view] no frame drawn yet: the window is shown again");
      view->window()->hide();
      view->window()->show();
      view->window()->requestActivate();
      if (blank < 40) ticks = 24;
    }
    if (--ticks <= 0 && timer) {
      killTimer(timer);
      timer = 0;
      LOG("[view] settled: state %u, %u frames drawn", last.layoutState, frames);
    }
  }

private:
  QIVIBuiltInSystemUI *sysui;
  int timer, ticks, beat;
  bool changing, allowed, loaded;
  unsigned frames, blank;
  int described;
  unsigned beats;
  SystemUI_LayoutInfo last;
  app_view lastView;
};

static void shell_static_metacall(QObject *o, QMetaObject::Call c, int id, void **a)
{
  VUShell *s = static_cast<VUShell *>(o);
  (void)a;
  if (c != QMetaObject::InvokeMetaMethod) return;
  if (id == 0) s->onWill();
  else if (id == 1) s->onDid();
  else if (id == 2) s->onCommand();
  else if (id == 3) s->onFrame();
}

static bool link_signal(QObject *sender, const char *signal, QObject *receiver, const char *slot, const char *what)
{
  QMetaObject::Connection c = QObject::connect(sender, signal, receiver, slot, Qt::AutoConnection);
  LOG("[view] connect %s: %s", what, c.d_ptr ? "ok" : "FAILED");
  return c.d_ptr != 0;
}

struct LateImport { void **slot; const char *name; };
extern "C" LateImport late_IVIExtension[];

static bool load_ivi()
{
  HANDLE m = LoadLibraryW(L"IVIExtension.dll");
  if (!m) { LOG("[view] IVIExtension.dll cannot be loaded, error %u", (unsigned)GetLastError()); return false; }
  for (LateImport *f = late_IVIExtension; f->slot; f++) {
    wchar_t w[200]; int i = 0;
    for (; f->name[i] && i < 199; i++) w[i] = (wchar_t)f->name[i];
    w[i] = 0;
    *f->slot = GetProcAddressW(m, w);
    if (!*f->slot) { LOG("[view] IVIExtension.dll has no %s", f->name); return false; }
  }
  register_app = (register_fn)GetProcAddressW(m, L"?registerAppDescriptions@QIVIBuiltInSystemUI@@QAAXVQString@@00W4SliderType@1@III_N@Z");
  wsprintfW(tile_picture, L"%sapp\\tile_icon.png", g_base);
  LOG("[view] IVIExtension.dll loaded");
  return true;
}

VUShell *shell_start(QQuickView *view)
{
  net_init_main();
  QIVIBuiltInSystemUI *sysui = load_ivi() ? new (ihu_alloc(1024)) QIVIBuiltInSystemUI() : 0;
  shell_meta.d.superdata = qobject_meta_import;
  VUShell *shell = new (ihu_alloc(sizeof(VUShell) + 64)) VUShell(view, sysui);
  link_signal(view->object(), "2frameSwapped()", shell, "1onFrame()", "frameSwapped");
  if (sysui) {
    link_signal(sysui->object(), "2notifyWillSetWidgetState()", shell, "1onWill()", "notifyWillSetWidgetState");
    link_signal(sysui->object(), "2notifyDidSetWidgetState()", shell, "1onDid()", "notifyDidSetWidgetState");
    SystemUI_StartUpInfo st = sysui->requestGetStartUpInformation();
    LOG("[view] start-up info: resume=%u category=%u audio=%u", st.isResume, st.appCategory, st.audioPriority);
    sysui->requestSwitchImageOperationOnTile(true);
  }
  return shell;
}

void shell_qml_loaded(VUShell *shell)
{
  QObject *root = reinterpret_cast<QObject *>(shell->view->rootObject());
  if (root) link_signal(root, "2command()", shell, "1onCommand()", "command");
  else LOG("[view] the QML did not load");
  shell->start();
}
