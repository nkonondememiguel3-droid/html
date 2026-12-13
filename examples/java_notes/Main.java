/*
 * Main.java - module 10 example: the C library embedded in Java.
 *
 * A notes app whose logic is Java and whose UI is index.html + app.css,
 * drawn by htmlui.dll through the binding in HtmlUi.java (Java FFM, no
 * JNI). The notes live in a Java list; the page is rebuilt from it, so a
 * reload of index.html keeps them.
 *
 *   java --enable-native-access=ALL-UNNAMED -Dhtmlui.dll=<path> Main.java
 *        [--selftest | --screenshot out.ppm]
 *
 * scripts/run-example.ps1 java_notes finds a JDK 22+ and the DLL for you.
 */
import java.io.IOException;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

public final class Main {
  record Note(String text, boolean urgent, boolean done) {}

  private final HtmlUi ui;
  private final List<Note> notes = new ArrayList<>();
  private String status = "Type a note and press Enter.";
  private int rendered; /* rows on the page: note-0 .. note-(rendered-1) */

  Main(HtmlUi ui) {
    this.ui = ui;
    notes.add(new Note("Try the Java binding", false, true));
    notes.add(new Note("Edit app.css while this runs", true, false));
  }

  /* --- the view: the page from the model ------------------------------ */

  void render() {
    HtmlUi.Node list = ui.byId("notes");
    if (list == null)
      return;
    for (int i = 0; i < rendered; ++i) {
      HtmlUi.Node old = ui.byId("note-" + i);
      if (old != null)
        old.remove();
    }
    rendered = notes.size();
    for (int i = 0; i < notes.size(); ++i) {
      Note n = notes.get(i);
      HtmlUi.Node row = ui.create("li");
      row.setAttr("id", "note-" + i);
      row.setAttr("data-index", Integer.toString(i));
      row.setAttr("tabindex", "0");
      row.addClass("note");
      if (n.urgent())
        row.addClass("urgent");
      if (n.done())
        row.addClass("done");
      HtmlUi.Node label = ui.create("span");
      label.addClass("text");
      label.setText(n.text());
      HtmlUi.Node del = ui.create("button");
      del.addClass("delete");
      del.setText("×");
      row.append(label);
      row.append(del);
      list.append(row);
    }
    long open = notes.stream().filter(n -> !n.done()).count();
    ui.byId("count").setText(open + " open, " + (notes.size() - open) + " done");
    ui.byId("status").setText(status);
    HtmlUi.Node empty = ui.byId("empty");
    if (notes.isEmpty())
      empty.removeClass("hidden");
    else
      empty.addClass("hidden");
  }

  private int indexOf(HtmlUi.Node row) {
    String i = row == null ? null : row.attr("data-index");
    return i == null ? -1 : Integer.parseInt(i);
  }

  /* --- handlers ----------------------------------------------------------- */

  void bind() {
    /* now and after every reload of index.html: a fresh, empty list */
    ui.bind("#notes", () -> {
      rendered = 0;
      render();
    });
    ui.on("#new", HtmlUi.EV_SUBMIT, e -> add());
    ui.on(".note", HtmlUi.EV_CLICK, e -> toggle(indexOf(e.current())));
    ui.on(".note", HtmlUi.EV_KEY_DOWN, e -> {
      if (e.key() == HtmlUi.KEY_DELETE)
        delete(indexOf(e.current()));
    });
    ui.on(".delete", HtmlUi.EV_CLICK, e -> {
      e.stopPropagation(); /* not a click on the row: no toggle */
      delete(indexOf(e.current().parent()));
    });
    ui.on("#clear", HtmlUi.EV_CLICK, e -> {
      int before = notes.size();
      notes.removeIf(Note::done);
      status = "Cleared " + (before - notes.size()) + " done note(s).";
      render();
    });
    ui.on("#text", HtmlUi.EV_INPUT, e -> {
      String v = e.target().value();
      ui.byId("chars").setText((v == null ? 0 : v.codePointCount(0, v.length())) + " / 80");
    });
  }

  void add() {
    HtmlUi.Node field = ui.byId("text");
    String text = field.value() == null ? "" : field.value().strip();
    if (text.isEmpty()) {
      status = "A note needs some text.";
      ui.byId("status").setText(status);
      return;
    }
    boolean urgent = ui.byId("urgent").checked();
    notes.add(new Note(text, urgent, false));
    field.setValue("");
    ui.byId("chars").setText("0 / 80");
    status = "Added “" + text + "”" + (urgent ? " (urgent)." : ".");
    render();
    field.focus();
  }

  void toggle(int i) {
    if (i < 0 || i >= notes.size())
      return;
    Note n = notes.get(i);
    notes.set(i, new Note(n.text(), n.urgent(), !n.done()));
    status = (n.done() ? "Reopened " : "Done: ") + n.text();
    render();
  }

  void delete(int i) {
    if (i < 0 || i >= notes.size())
      return;
    status = "Deleted “" + notes.remove(i).text() + "”.";
    render();
  }

  /* --- self test ------------------------------------------------------------ */

  private static int failures;

  private static void check(boolean ok, String what) {
    System.out.println((ok ? "  ok  " : "  FAILED  ") + what);
    if (!ok)
      ++failures;
  }

  private int rgbAt(byte[] px, int width, int x, int y) {
    int i = (y * width + x) * 4;
    return (px[i] & 0xFF) << 16 | (px[i + 1] & 0xFF) << 8 | (px[i + 2] & 0xFF);
  }

  int selftest(Path screenshot) throws IOException {
    ui.step();
    check(ui.byId("note-0") != null && ui.byId("note-1").hasClass("urgent")
              && ui.byId("note-0").hasClass("done"),
          "the page is built from the Java list");
    check("1 open, 1 done".equals(ui.byId("count").text()), "the counter says 1 open, 1 done");

    HtmlUi.Node field = ui.byId("text");
    ui.click(field);
    ui.type("Ship module 10");
    check("Ship module 10".equals(field.value()) && "14 / 80".equals(ui.byId("chars").text()),
          "typing reaches Java through INPUT events");
    ui.key(HtmlUi.KEY_ENTER, 0);
    check(notes.size() == 3 && "Ship module 10".equals(ui.byId("note-2").text().replace("×", ""))
              && "".equals(field.value()) && field.equals(ui.focused()),
          "Enter submits: Java adds the note, clears and refocuses the field");

    ui.click(ui.byId("urgent"));
    ui.click(field);
    ui.type("Café ☕ at 4");
    ui.click(ui.byId("add"));
    check(notes.size() == 4 && notes.get(3).urgent()
              && notes.get(3).text().equals("Café ☕ at 4"),
          "the checkbox and the Add button; Unicode survives the round trip");

    ui.click(ui.byId("add")); /* empty */
    check(notes.size() == 4 && status.startsWith("A note needs"), "an empty note is refused");

    ui.click(ui.byId("note-2"));
    check(notes.get(2).done() && ui.byId("note-2").hasClass("done"), "clicking a note marks it done");

    ui.byId("note-0").focus();
    ui.key(HtmlUi.KEY_DELETE, 0);
    check(notes.size() == 3 && !notes.get(0).text().equals("Try the Java binding"),
          "Delete on a focused note removes it");

    ui.click(ui.byId("note-0").lastChild()); /* its x button */
    check(notes.size() == 2 && notes.get(0).text().equals("Ship module 10"),
          "the x button deletes its own note, not the row's click");

    ui.click(ui.byId("clear"));
    check(notes.stream().noneMatch(Note::done) && status.startsWith("Cleared 1"),
          "Clear done removes the done notes");

    ui.step();
    byte[] px = ui.pixels();
    int width = ui.size()[0];
    check(rgbAt(px, width, 5, 5) == 0x2E7D32, "the header is drawn in its CSS colour");
    if (screenshot != null) {
      int[] wh = ui.size();
      try (OutputStream out = Files.newOutputStream(screenshot)) {
        out.write(("P6\n" + wh[0] + " " + wh[1] + "\n255\n").getBytes());
        for (int i = 0; i < wh[0] * wh[1]; ++i)
          out.write(px, i * 4, 3);
      }
      check(true, "screenshot written to " + screenshot);
    }
    check(ui.validationErrors() == 0, "no Vulkan validation errors");
    System.out.println(failures == 0 ? "selftest passed" : "selftest FAILED");
    return failures == 0 ? 0 : 1;
  }

  /* --- main -------------------------------------------------------------------- */

  public static void main(String[] args) throws IOException {
    String dll = System.getProperty("htmlui.dll", "htmlui.dll");
    boolean test = args.length > 0 && (args[0].equals("--selftest") || args[0].equals("--screenshot"));
    Path shot = args.length > 1 && args[0].equals("--screenshot") ? Path.of(args[1]) : null;
    try (HtmlUi ui = new HtmlUi(Path.of(dll))) {
      ui.open("index.html", "java_notes — module 10: htmlui from Java", 720, 520,
              test ? HtmlUi.HEADLESS : HtmlUi.HOT_RELOAD);
      Main app = new Main(ui);
      app.bind();
      if (test) {
        int code = app.selftest(shot);
        System.exit(code);
      }
      ui.run();
    }
  }
}
