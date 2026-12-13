/*
 * HtmlUi.java - a small Java binding of htmlui.dll, with the Foreign
 * Function & Memory API (java.lang.foreign, final since JDK 22). No JNI,
 * no generated code: each C function is a MethodHandle, each handler an
 * upcall stub.
 *
 * The values below are the frozen ABI of htmlui 1.x (htmlui.h); the
 * constructor refuses a library of another major version.
 *
 * Threading: like the C library, an app belongs to the thread that opened
 * it; handlers run on that thread, inside run() or step().
 */
import static java.lang.foreign.ValueLayout.ADDRESS;
import static java.lang.foreign.ValueLayout.JAVA_FLOAT;
import static java.lang.foreign.ValueLayout.JAVA_INT;
import static java.lang.foreign.ValueLayout.JAVA_LONG;

import java.lang.foreign.Arena;
import java.lang.foreign.FunctionDescriptor;
import java.lang.foreign.Linker;
import java.lang.foreign.MemorySegment;
import java.lang.foreign.SymbolLookup;
import java.lang.invoke.MethodHandle;
import java.lang.invoke.MethodHandles;
import java.lang.invoke.MethodType;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

final class HtmlUi implements AutoCloseable {
  /* ui_event_type */
  static final int EV_CLICK = 2, EV_KEY_DOWN = 7, EV_TEXT = 9, EV_FOCUS = 10,
      EV_BLUR = 11, EV_INPUT = 13, EV_CHANGE = 14, EV_SUBMIT = 15;
  /* plat keys and modifiers */
  static final int KEY_BACKSPACE = 8, KEY_TAB = 9, KEY_ENTER = 13,
      KEY_ESCAPE = 27, KEY_DELETE = 265;
  static final int MOD_SHIFT = 1, MOD_CTRL = 2, MOD_ALT = 4;
  /* htmlui_open flags */
  static final int HEADLESS = 1, HOT_RELOAD = 2;

  /** A handler: the event and the element whose selector matched. */
  interface Handler {
    void handle(Event event);
  }

  /** The event being dispatched; valid only during the handler. */
  final class Event {
    final MemorySegment ptr;

    Event(MemorySegment ptr) {
      this.ptr = ptr;
    }

    int type() {
      return (int) call(eventType, ptr);
    }

    Node target() {
      return Node.of(HtmlUi.this, (MemorySegment) call(eventTarget, ptr));
    }

    Node current() {
      return Node.of(HtmlUi.this, (MemorySegment) call(eventCurrent, ptr));
    }

    int key() {
      return (int) call(eventKey, ptr);
    }

    int mods() {
      return (int) call(eventMods, ptr);
    }

    /** The event goes no further up the tree. */
    void stopPropagation() {
      call(stopPropagation, ptr);
    }

    /** Skips the built-in action (focus, toggle, submit, typing...). */
    void preventDefault() {
      call(preventDefault, ptr);
    }
  }

  /** An element of the document (a dom_node*); compare with equals. */
  record Node(HtmlUi ui, MemorySegment ptr) {
    static Node of(HtmlUi ui, MemorySegment p) {
      return p.equals(MemorySegment.NULL) ? null : new Node(ui, p);
    }

    String text() {
      MemorySegment s = (MemorySegment) ui.call(ui.text, ptr);
      if (s.equals(MemorySegment.NULL))
        return null;
      try {
        return s.reinterpret(Long.MAX_VALUE).getString(0);
      } finally {
        ui.call(ui.memFree, s);
      }
    }

    void setText(String t) {
      try (Arena a = Arena.ofConfined()) {
        ui.check((int) ui.call(ui.setText, ptr, a.allocateFrom(t)), "text");
      }
    }

    String attr(String name) {
      try (Arena a = Arena.ofConfined()) {
        MemorySegment len = a.allocate(JAVA_LONG);
        MemorySegment v =
            (MemorySegment) ui.call(ui.domAttr, ptr, a.allocateFrom(name), len);
        if (v.equals(MemorySegment.NULL))
          return null;
        byte[] bytes = v.reinterpret(len.get(JAVA_LONG, 0))
            .toArray(java.lang.foreign.ValueLayout.JAVA_BYTE);
        return new String(bytes, java.nio.charset.StandardCharsets.UTF_8);
      }
    }

    void setAttr(String name, String value) {
      try (Arena a = Arena.ofConfined()) {
        ui.check((int) ui.call(ui.domSetAttr, ptr, a.allocateFrom(name),
                               a.allocateFrom(value)), "attribute");
      }
    }

    void addClass(String c) {
      try (Arena a = Arena.ofConfined()) {
        ui.call(ui.addClass, ptr, a.allocateFrom(c));
      }
    }

    void removeClass(String c) {
      try (Arena a = Arena.ofConfined()) {
        ui.call(ui.removeClass, ptr, a.allocateFrom(c));
      }
    }

    boolean hasClass(String c) {
      try (Arena a = Arena.ofConfined()) {
        return (int) ui.call(ui.hasClass, ptr, a.allocateFrom(c)) != 0;
      }
    }

    Node parent() {
      return of(ui, (MemorySegment) ui.call(ui.domParent, ptr));
    }

    Node lastChild() {
      return of(ui, (MemorySegment) ui.call(ui.domLastChild, ptr));
    }

    void append(Node child) {
      ui.check((int) ui.call(ui.domAppend, ptr, child.ptr), "append");
    }

    void remove() {
      ui.check((int) ui.call(ui.domRemove, ptr), "remove");
    }

    /** A form field's value (text fields, textareas). */
    String value() {
      MemorySegment v = (MemorySegment) ui.call(ui.value, ui.ui, ptr);
      return v.equals(MemorySegment.NULL) ? null
                                          : v.reinterpret(Long.MAX_VALUE).getString(0);
    }

    void setValue(String v) {
      try (Arena a = Arena.ofConfined()) {
        ui.check((int) ui.call(ui.setValue, ui.ui, ptr, a.allocateFrom(v)), "value");
      }
    }

    boolean checked() {
      return (int) ui.call(ui.checked, ui.ui, ptr) != 0;
    }

    void focus() {
      ui.call(ui.focus, ui.ui, ptr);
    }

    /** Clicks its centre (tests, automation); false if not displayed. */
    boolean click() {
      return (int) ui.call(ui.click, ui.app, ptr) != 0;
    }
  }

  private static final Linker LINKER = Linker.nativeLinker();
  private final SymbolLookup lib;
  private final MethodHandle version, open, appUi, appRun, appStep, appDestroy,
      appInvalidate, appSize, appStats, readPixels, uiDocument, on, byId, text, setText,
      memFree, eventType, eventTarget, eventCurrent, eventKey, eventMods,
      createElement, domAppend, domRemove, domParent, domLastChild, domAttr,
      domSetAttr, uiPage, pageBind, stopPropagation, preventDefault,
      addClass, removeClass, hasClass, value, setValue, checked, focus, focused,
      click, type, key;
  private final Arena arena = Arena.ofShared(); /* upcall stubs, app life */
  private final List<Handler> handlers = new ArrayList<>();
  private final List<Runnable> bindings = new ArrayList<>();
  private final MemorySegment dispatchStub, bindStub;
  private MemorySegment app = MemorySegment.NULL, ui = MemorySegment.NULL;
  private RuntimeException failure; /* thrown by a handler */

  HtmlUi(Path dll) {
    lib = SymbolLookup.libraryLookup(dll, Arena.global());
    var A = ADDRESS;
    version = fn("htmlui_version", JAVA_INT);
    open = fn("htmlui_open", JAVA_INT, A, A, JAVA_INT, JAVA_INT, JAVA_INT, A);
    appUi = fn("ui_app_ui", A, A);
    appRun = fn("ui_app_run", JAVA_INT, A);
    appStep = fn("ui_app_step", JAVA_INT, A, JAVA_INT);
    appDestroy = fnVoid("ui_app_destroy", A);
    appInvalidate = fnVoid("ui_app_invalidate", A);
    appSize = fnVoid("ui_app_size", A, A, A);
    appStats = fnVoid("ui_app_get_stats", A, A);
    readPixels = fn("ui_app_read_pixels", JAVA_INT, A, A, JAVA_LONG);
    uiDocument = fn("ui_document", A, A);
    on = fn("ui_on", JAVA_INT, A, A, JAVA_INT, A, A);
    byId = fn("htmlui_by_id", A, A, A);
    text = fn("htmlui_text", A, A);
    setText = fn("htmlui_set_text", JAVA_INT, A, A);
    memFree = fnVoid("ui_mem_free", A);
    eventType = fn("htmlui_event_type", JAVA_INT, A);
    eventTarget = fn("htmlui_event_target", A, A);
    eventCurrent = fn("htmlui_event_current", A, A);
    eventKey = fn("htmlui_event_key", JAVA_INT, A);
    eventMods = fn("htmlui_event_mods", JAVA_INT, A);
    createElement = fn("dom_create_element", JAVA_INT, A, A, A);
    domAppend = fn("dom_append", JAVA_INT, A, A);
    domRemove = fn("dom_remove", JAVA_INT, A);
    domParent = fn("dom_parent", A, A);
    domLastChild = fn("dom_last_child", A, A);
    uiPage = fn("ui_page", A, A);
    pageBind = fn("page_bind", JAVA_INT, A, A, A, A);
    stopPropagation = fnVoid("ui_stop_propagation", A);
    preventDefault = fnVoid("ui_prevent_default", A);
    domAttr = fn("dom_attr", A, A, A, A);
    domSetAttr = fn("dom_set_attr", JAVA_INT, A, A, A);
    addClass = fn("dom_add_class", JAVA_INT, A, A);
    removeClass = fn("dom_remove_class", JAVA_INT, A, A);
    hasClass = fn("dom_has_class", JAVA_INT, A, A);
    value = fn("ui_value", A, A, A);
    setValue = fn("ui_set_value", JAVA_INT, A, A, A);
    checked = fn("ui_checked", JAVA_INT, A, A);
    focus = fn("ui_focus", JAVA_INT, A, A);
    focused = fn("ui_focused", A, A);
    click = fn("htmlui_click", JAVA_INT, A, A);
    type = fnVoid("htmlui_type", A, A);
    key = fnVoid("htmlui_key", A, JAVA_INT, JAVA_INT);

    int v = (int) call(version);
    if (v >> 16 != 1)
      throw new IllegalStateException("htmlui " + (v >> 16) + ".x: this binding is for 1.x");
    try {
      MethodHandle d = MethodHandles.lookup().findVirtual(HtmlUi.class, "dispatch",
          MethodType.methodType(void.class, MemorySegment.class, MemorySegment.class,
                                MemorySegment.class)).bindTo(this);
      dispatchStub = LINKER.upcallStub(d, FunctionDescriptor.ofVoid(A, A, A), arena);
      MethodHandle b = MethodHandles.lookup().findVirtual(HtmlUi.class, "bound",
          MethodType.methodType(void.class, MemorySegment.class, MemorySegment.class,
                                MemorySegment.class)).bindTo(this);
      bindStub = LINKER.upcallStub(b, FunctionDescriptor.ofVoid(A, A, A), arena);
    } catch (ReflectiveOperationException e) {
      throw new IllegalStateException(e);
    }
  }

  /** Opens the page (flags: HEADLESS, HOT_RELOAD). */
  void open(String htmlPath, String title, int width, int height, int flags) {
    try (Arena a = Arena.ofConfined()) {
      MemorySegment out = a.allocate(ADDRESS);
      check((int) call(open, a.allocateFrom(htmlPath), a.allocateFrom(title), width,
                       height, flags, out), "open " + htmlPath);
      app = out.get(ADDRESS, 0);
      ui = (MemorySegment) call(appUi, app);
    }
  }

  /** Calls `h` for events of `type` on elements matching `selector`. */
  void on(String selector, int type, Handler h) {
    handlers.add(h);
    try (Arena a = Arena.ofConfined()) {
      check((int) call(on, ui, a.allocateFrom(selector), type, dispatchStub,
                       MemorySegment.ofAddress(handlers.size() - 1)), "on " + selector);
    }
  }

  /** Runs `r` for each element matching `selector` now and after every
   *  reload of the HTML file (page_bind): where the page is (re)built. */
  void bind(String selector, Runnable r) {
    bindings.add(r);
    try (Arena a = Arena.ofConfined()) {
      check((int) call(pageBind, call(uiPage, ui), a.allocateFrom(selector), bindStub,
                       MemorySegment.ofAddress(bindings.size() - 1)), "bind " + selector);
    }
    rethrow();
  }

  private void bound(MemorySegment page, MemorySegment element, MemorySegment ud) {
    try {
      bindings.get((int) ud.address()).run();
    } catch (RuntimeException e) {
      if (failure == null)
        failure = e;
    }
  }

  /* One upcall stub for all handlers: userdata is the handler's index.
   * An exception must not unwind through C, so it is kept and rethrown
   * when control is back in Java. */
  private void dispatch(MemorySegment u, MemorySegment ev, MemorySegment ud) {
    try {
      handlers.get((int) ud.address()).handle(new Event(ev));
    } catch (RuntimeException e) {
      if (failure == null)
        failure = e;
    }
  }

  private void rethrow() {
    RuntimeException e = failure;
    failure = null;
    if (e != null)
      throw e;
  }

  /** Until the window closes. */
  void run() {
    int st = (int) call(appRun, app);
    rethrow();
    check(st, "run");
  }

  /** Handles what is pending (and draws); false once closed. */
  boolean step() {
    boolean open = (int) call(appStep, app, 0) != 0;
    rethrow();
    return open;
  }

  /** After changing the DOM from outside a handler. */
  void invalidate() {
    call(appInvalidate, app);
  }

  Node byId(String id) {
    try (Arena a = Arena.ofConfined()) {
      return Node.of(this, (MemorySegment) call(byId, app, a.allocateFrom(id)));
    }
  }

  Node create(String tag) {
    try (Arena a = Arena.ofConfined()) {
      MemorySegment out = a.allocate(ADDRESS);
      check((int) call(createElement, call(uiDocument, ui), a.allocateFrom(tag), out),
            "create <" + tag + ">");
      return Node.of(this, out.get(ADDRESS, 0));
    }
  }

  Node focused() {
    return Node.of(this, (MemorySegment) call(focused, ui));
  }

  /* --- driving (tests) ----------------------------------------------- */

  void type(String text) {
    try (Arena a = Arena.ofConfined()) {
      call(type, app, a.allocateFrom(text));
    }
    rethrow();
  }

  void key(int k, int mods) {
    call(key, app, k, mods);
    rethrow();
  }

  boolean click(Node n) {
    boolean ok = n.click();
    rethrow();
    return ok;
  }

  /** Headless: the last frame, RGBA rows; size() gives its width. */
  byte[] pixels() {
    int[] wh = size();
    long n = (long) wh[0] * wh[1] * 4;
    try (Arena a = Arena.ofConfined()) {
      MemorySegment buf = a.allocate(n);
      check((int) call(readPixels, app, buf, n), "read pixels");
      return buf.toArray(java.lang.foreign.ValueLayout.JAVA_BYTE);
    }
  }

  int[] size() {
    try (Arena a = Arena.ofConfined()) {
      MemorySegment w = a.allocate(JAVA_INT), h = a.allocate(JAVA_INT);
      call(appSize, app, w, h);
      return new int[] {w.get(JAVA_INT, 0), h.get(JAVA_INT, 0)};
    }
  }

  /** Vulkan validation errors so far (debug builds of the DLL). */
  int validationErrors() {
    try (Arena a = Arena.ofConfined()) {
      MemorySegment s = a.allocate(24, 8); /* ui_app_stats */
      call(appStats, app, s);
      return s.get(JAVA_INT, 8); /* validation_errors */
    }
  }

  @Override
  public void close() {
    call(appDestroy, app);
    app = ui = MemorySegment.NULL;
    arena.close();
  }

  /* --- plumbing --------------------------------------------------------- */

  private MethodHandle fn(String name, java.lang.foreign.MemoryLayout ret,
                          java.lang.foreign.MemoryLayout... args) {
    return LINKER.downcallHandle(find(name), FunctionDescriptor.of(ret, args));
  }

  private MethodHandle fnVoid(String name, java.lang.foreign.MemoryLayout... args) {
    return LINKER.downcallHandle(find(name), FunctionDescriptor.ofVoid(args));
  }

  private MemorySegment find(String name) {
    return lib.find(name).orElseThrow(
        () -> new IllegalStateException("htmlui.dll has no " + name));
  }

  Object call(MethodHandle h, Object... args) {
    try {
      return h.invokeWithArguments(args);
    } catch (RuntimeException | Error e) {
      throw e;
    } catch (Throwable t) {
      throw new IllegalStateException(t);
    }
  }

  void check(int status, String what) {
    if (status != 0)
      throw new IllegalStateException(what + ": status " + status);
  }
}
