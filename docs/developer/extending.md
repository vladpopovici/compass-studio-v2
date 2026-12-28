# Changing the application

## Rules

- **Text and code in one commit.** A change that a user can see comes with its text in `docs/user` and
  a line in [What’s new](../user/whats-new.md). `docs_tests` fails if a command, key or option is missing
  from the reference; it cannot notice that a description is wrong.
- **Fluid first.** Nothing slow on the main thread. Measure before and after a change to
  drawing or loading; see [Testing](testing.md#speed).
- **No network, no telemetry, no slide data** in the repository: no pictures of real slides and no names or
  paths of them.
- **Never write to a file of COMPASS**, and do not change the curation file without the browser version.
- **Decisions** that were weighed against others go into the [decision log](../decisions.md).
- **Style:** as the code around it. Names say what a thing is, comments say why. Commit messages describe
  the change in plain words.

## Add a command

1. Add the action where its menu is made: `MainWindow::buildMenus`, `EditBar` for tools and
   editing, or `AnnotationActions` for databases, layers and groups.
2. Give it a key only if it is used often. Check in the [reference](../user/reference.md) that the key
   is free.
3. Add a row to the reference, under the name of the menu, and describe it on the page of its subject.
4. Add a test to `tests/ui_tests.cpp`.

## Add a tool

1. Add it to `Tools::Tool` and handle it in `press`, `drag`, `release` and `click` of `Tools`. These get
   positions in level-0 pixels. `paint` draws over the slide.
2. Add an icon in `icons.cpp` and a button in `EditBar`, with one sentence on how to use it.
3. Name its page in `MainWindow::helpTopic`, and add it to the table in
   [Drawing and editing](../user/editing.md#drawing).

## Add a panel

1. Make a widget in `src/ui` and put it in a `QDockWidget` in the constructor of `MainWindow`.
2. Give it a page: `HelpWindow::setTopic(dock, "page.md#heading")`.
3. Add its toggle to the View menu and the reference.

## Add a setting

Extend `Settings` and `SettingsDialog`, apply it in `MainWindow::apply`, and describe it in the
[reference](../user/reference.md#settings).

## Add a page to the guide

Write it in `docs/user`, starting with `# Title`, and add its name to `HelpWindow::pages`. Links go to
other pages (`editing.md#drawing`) or to the web with their full address. The help shows headings,
lists, tables, code and pictures. Keep each picture in a paragraph of its own.
