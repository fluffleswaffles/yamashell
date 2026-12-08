# UI element inventory (ryui-lib step 1)

Every UI element we could think of, what GTK and Qt call it, and whether yamashell has it.

- **GTK** = GTK 4, plus libadwaita (marked *Adw*), GNOME's mobile/adaptive layer. *(dep.)* = deprecated in GTK 4.10+ but still there.
- **Qt** = Qt 6 Widgets / Qt Quick Controls (QML). *QML* marks the Quick-only ones.
- **yamashell** = present / not present, checked against the source on 2026-12-09. "Where" says which file has it. *shell* means only the compositor UI has it (`ui.h` layers), so apps can't use it. *apps* means it is in the app side (`apps/common` or a single app).
- "—" = the toolkit has no such element.

Present doesn't mean reusable. Most present elements are drawn inline in one app (`settings.c`, `clock.c`, ...) and some exist two or three times. Only `field.c`, `modal.c`, `keyboard.c` and `motion.h` (scroll and springs) are shared today. Step 2 has to extract the rest.

## 1. Windows and top-level surfaces

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Application window | `GtkApplicationWindow`, `AdwApplicationWindow` | `QMainWindow` / `ApplicationWindow` | present | `app.c` `app_run`, one xdg toplevel per app |
| Plain dialog window | `AdwDialog`, `GtkWindow` (modal) | `QDialog` / `Dialog` | present | `modal.c`, a dimmed spring card |
| Alert / message box | `AdwAlertDialog`, `GtkAlertDialog` | `QMessageBox` / `MessageDialog` | present | `modal()` with title, body and 1 button |
| Confirm dialog (2–3 buttons) | `AdwAlertDialog` responses | `QMessageBox` buttons / `DialogButtonBox` | present | `modal()`, up to `MODAL_BUTTONS` 3 |
| Input dialog | `AdwAlertDialog` + extra child | `QInputDialog` | present | `modal_entry()`: masked or numeric field, `modal_error()` shake |
| About dialog | `AdwAboutDialog`, `GtkAboutDialog` | `QMessageBox::about` | not present | Settings has an "About phone" *page*, no reusable dialog |
| Preferences window | `AdwPreferencesDialog` | — (`QDialog` by hand) | not present | the Settings app is that layout, hand-drawn |
| Wizard / assistant | `GtkAssistant` *(dep.)* | `QWizard` | not present | the screen-lock setup chains modals instead (`settings.c lk_*`) |
| Splash screen | — | `QSplashScreen` | not present | |
| Popover (anchored bubble) | `GtkPopover` | — / `Popup` | present (shell) | `home.c` `pop_open`: long-press menu |
| Tooltip | `GtkTooltip` | `QToolTip` / `ToolTip` | not present | no hover on a phone. Long-press hint could replace it |
| What's-this help | — | `QWhatsThis` | not present | |
| Toast / snackbar | `AdwToast`, `AdwToastOverlay` | — | present (shell) | `shade.c` toast, only for notifications. Apps can't post an in-app toast |
| System notification | `GNotification` | `QSystemTrayIcon::showMessage` | present (shell) | `notify.c`, the `org.freedesktop.Notifications` server |
| Bottom sheet | `AdwBottomSheet` | `Drawer` (edge: bottom) | present (shell) | `home.c` widgets sheet, `tiles.c` edit sheet |
| Side drawer | `AdwOverlaySplitView` | `Drawer` | not present | the app menu is a full-screen sheet. Messages' contact picker slides in as a page |
| Full-screen overlay page | `AdwNavigationPage` pushed | `StackView.push` | present | `phone.c` editor, `messages.c` picker, `clock.c` sheet: 3 copies |
| On-screen display (OSD) | — | — | present (shell) | `shade.c` `osd_draw` volume plate, `jack_osd_draw` |
| Dock panel / floating tool window | — | `QDockWidget` | not present | desktop-only |
| MDI area | — | `QMdiArea` | not present | desktop-only |
| Window controls (min/max/close) | `GtkWindowControls` | — (QPA) | not present | server-side decoration, apps draw no title bar on purpose |

## 2. Layout containers

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Horizontal / vertical box | `GtkBox` | `QHBoxLayout` `QVBoxLayout` / `RowLayout` `ColumnLayout` | not present | **no layout engine**: every element sits at hand-computed `x,y` (`y+=ROW`) |
| Grid layout | `GtkGrid` | `QGridLayout` / `GridLayout` | not present | grids are computed by hand (wallpapers, home, dialpad) |
| Absolute placement | `GtkFixed` | `setGeometry` / `x:` `y:` | present | the whole `fill`/`text`/`icon` API |
| Center box (start, center, end) | `GtkCenterBox` | — | not present | |
| Flow / wrap box | `GtkFlowBox`, `AdwWrapBox` | — (`Flow` in QtQuick) | not present | the clock's day chips are one fixed row |
| Form layout (label + field) | — | `QFormLayout` | present | contacts, phone editor, clock label: label above `field_draw`, inline |
| Max-width clamp | `AdwClamp` | — | not present | some code hand-clamps (`fminf(app_w-48,440)` in `modal.c`) |
| Aspect frame | `GtkAspectFrame` | — | not present | the camera computes its frame itself |
| Overlay (child over child) | `GtkOverlay` | stacking / `Overlay` | not present | drawing order only |
| Stack (one child visible) | `GtkStack` | `QStackedWidget` / `StackLayout` | present | every app switches pages by hand |
| Page stack with slide transitions | `AdwNavigationView` | `StackView` | present | `settings.c` `slide`+`sub`, `messages.c` `slide`, `clock.c` `sheet` springs: per app |
| Split / master-detail view | `AdwNavigationSplitView` | `SplitView` | not present | would be useful on 640x480 landscape |
| Paned / splitter | `GtkPaned` | `QSplitter` / `SplitView` | not present | |
| Scrolled area | `GtkScrolledWindow` | `QScrollArea` / `ScrollView` / `Flickable` | present | `motion.h` `struct scroll`: thrown, rubber-band ends. Shared |
| Kinetic scrolling | built in | `QScroller` / `Flickable` | present | `motion.h` |
| Viewport / clip | `GtkViewport` | viewport | present | `clip()`, `app_view()`, `app_offset()` |
| Frame / group box | `GtkFrame` | `QGroupBox`, `QFrame` / `GroupBox`, `Frame` | not present | settings groups are a muted heading plus separators, no box |
| Card / pane | `.card` CSS class | `Pane` | present | modal card, `devmenu.c card()`, task cards, home widget cards |
| Expander / collapsible | `GtkExpander` | `QToolBox` | not present | |
| Revealer (animated show/hide) | `GtkRevealer` | `Behavior` / `Transition` | not present | springs (`motion.h`) do it ad hoc |
| Carousel / pager | `AdwCarousel` | `SwipeView` | present (shell) | home pages, shade tile pages. Apps: clock and phone tab pages slide side by side |
| Header bar | `GtkHeaderBar`, `AdwHeaderBar` | — / `ToolBar` | present | `settings.c header()`, `clock.c` editor header with Save, large titles in messages and phone: 4 versions |
| Toolbar | — | `QToolBar` / `ToolBar` | present | camera's button strip with "more" overflow (`camera.c strip`) |
| Bottom action bar | `GtkActionBar` | — / `footer: ToolBar` | present | messages composer, contacts and phone Save/Delete, phone call bar: inline |
| App status bar | `GtkStatusbar` *(dep.)* | `QStatusBar` | not present | the system status bar is in the shell |
| Menu bar | `GtkPopoverMenuBar` | `QMenuBar` / `MenuBar` | not present | desktop-only |

## 3. Buttons and actions

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Push button (text + icon) | `GtkButton`, `AdwButtonContent` | `QPushButton` / `Button` | present | `settings.c button()` (pill), `clock.c button()` (tile/accent), contacts and phone inline: 3+ copies, different shapes |
| Primary / suggested button | `.suggested-action` | default button / `highlighted` | present | accent gradient (`C_ACCENT`) |
| Destructive button | `.destructive-action` | — | present | red `0xb84141` gradient: stopwatch stop, call end. Hard-coded colour |
| Icon-only button | `GtkButton` (icon) | `QToolButton` / `ToolButton`, `RoundButton` | present | back bubble, clock ▲▼, messages compose |
| Flat / text-only button | `.flat` | `setFlat` / `flat: true` | not present | every button is a filled tile |
| Toggle button | `GtkToggleButton` | `QPushButton` checkable | present | camera flash/torch buttons, clock day chips |
| Check box | `GtkCheckButton` | `QCheckBox` / `CheckBox` | present | `settings.c choice()`: a round check. Same picture as radio |
| Radio button | `GtkCheckButton` (group) | `QRadioButton` / `RadioButton` | present | `settings.c choice()` with one picked. Looks like the check box |
| Switch | `GtkSwitch` | — / `Switch` | present | `clock.c toggle()` only. Settings uses check circles for on/off |
| Menu button (opens a menu) | `GtkMenuButton` | `QToolButton` + menu | not present | |
| Split button | `AdwSplitButton` | `QToolButton` MenuButtonPopup | not present | |
| Link button | `GtkLinkButton` | `QCommandLinkButton` | not present | |
| Floating action button | — | `RoundButton` | not present | closest: messages' round compose button in the header |
| Segmented control / toggle group | `AdwToggleGroup` | `QButtonGroup` / `ButtonGroup` | present | `clock.c draw_tabs` (sliding accent pill) |
| Chip / pill | — | — | present | clock day chips (M–S), timer presets |
| Dialog button row | response area | `QDialogButtonBox` / `DialogButtonBox` | present | `modal.c button_box` |
| Hold-to-confirm button | — | — / `DelayButton` | not present | |
| Slide-to-confirm | — | — | present (shell) | `powermenu.c` knobs |

## 4. Text display

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Label | `GtkLabel`, `GtkInscription` | `QLabel` / `Label` | present | `text()` |
| Title / heading styles | `.title-1`…`.title-4` | font roles | present | `F_LIGHT` 28–34 titles, `F_TEXT` 19 rows, 15 secondary at .65 alpha |
| Wrapped paragraph | `GtkLabel` wrap | `QLabel` wordWrap / `wrapMode` | present | `modal.c wrap()`, `messages.c wrapped()`: 2 copies |
| Elided text (…) | ellipsize | `QFontMetrics::elidedText` / `elide` | present (shell) | `draw.c fit_text`. Apps only clip |
| Rich text / markup | Pango markup | `QLabel` RichText / `textFormat` | not present | |
| Selectable / copyable label | `selectable` | `TextSelectableByMouse` | not present | |
| Badge / counter | — (`.numeric` pill by hand) | — | not present | the status bar shows note icons, no counts |
| Big numeric readout | — | `QLCDNumber` | present | `clock.c roll_draw` rolling digits, stopwatch |
| Empty state / status page | `AdwStatusPage` | — | present | messages, phone and settings "Nothing here yet": 3 copies |
| Banner / info bar | `AdwBanner`, `GtkInfoBar` *(dep.)* | — (KDE: `KMessageWidget`) | not present | |
| Footnote / help under a group | `AdwPreferencesGroup` description | — | present | settings hint lines, inline |
| Keyboard shortcut label | `GtkShortcutLabel` | `QKeySequence` text | not present | |

## 5. Text input

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Single-line entry | `GtkEntry`, `GtkText` | `QLineEdit` / `TextField` | present | `field.c`. Shared |
| Placeholder text | placeholder-text | placeholderText | present | `field_draw` |
| Blinking caret | built in | built in | present | `app_caret()` |
| Multi-line text | `GtkTextView` | `QPlainTextEdit` / `TextArea` | present | `field_draw(...,multiline)`, messages body |
| Password entry | `GtkPasswordEntry`, `AdwPasswordEntryRow` | `QLineEdit` Password / `echoMode` | present | inside `modal_entry` and `lock.c` only. `field.c` itself can't mask |
| PIN entry | — | — | present | `lock.c` PIN pane, `modal_entry(numeric)` |
| Numeric-only entry | `GtkSpinButton` / input-purpose | `QIntValidator`, `inputMethodHints` | present | `app_numeric()`: letter keys type their Fn digits |
| Search entry | `GtkSearchEntry` | `QLineEdit` + clear / `SearchField` | present (shell) | app menu search (`ui.c query`). Apps: none |
| Search bar (reveals on typing) | `GtkSearchBar` | — | present (shell) | app menu: typing filters |
| Inline editable row / label | `GtkEditableLabel`, `AdwEntryRow` | — | present | settings APN row turns into a field in place |
| Spin button | `GtkSpinButton`, `AdwSpinRow` | `QSpinBox` / `SpinBox` | not present | clock uses wheels and ▲▼ buttons instead |
| Combo box with entry | `GtkComboBoxText` *(dep.)* | `QComboBox` editable | not present | |
| Autocomplete | `GtkEntryCompletion` *(dep.)* | `QCompleter` | not present | messages' "To" field could use it |
| Input mask | — | `QLineEdit::inputMask` | not present | |
| Rich text editor | `GtkTextView` + tags | `QTextEdit` | not present | |
| Text selection / handles | built in | built in | not present | `field.c` has a cursor only, no selection |
| Cut / copy / paste menu | built in | built in | not present | the shell supports `wl_data_device` but `field.c` doesn't use it |
| On-screen keyboard | — (OSK is separate: Squeekboard) | Qt Virtual Keyboard `InputPanel` | present | `keyboard.c` letters + numeric. Shared |
| Symbol / special char picker | `GtkEmojiChooser` (emoji) | — | present (shell) | `shade.c symbols_*`, Sym key. No emoji |
| Key sequence editor | — | `QKeySequenceEdit` | not present | |

## 6. Selection and value controls

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Dropdown / combo box | `GtkDropDown` | `QComboBox` / `ComboBox` | not present | yamashell opens a picker page instead (Android style) |
| Combo row (row → choice page) | `AdwComboRow` | — | present | `settings.c picker_row` + `draw_picker` |
| Slider | `GtkScale` | `QSlider` / `Slider` | present | `settings.c slider()`, shell `shade_draw_sliders`, OSD: 3 copies |
| Range slider (two knobs) | — | — / `RangeSlider` | not present | |
| Scale with ticks / marks | `gtk_scale_add_mark` | tickPosition | not present | haptic ticks only |
| Dial / knob | — | `QDial` / `Dial` | not present | |
| Wheel / drum picker | — | — / `Tumbler` | present | `clock.c struct wheel`: cyclic, flingable, haptic |
| Time picker | — | `QTimeEdit` | present | clock editor (HH:MM wheels + typed digits), not reusable |
| Date picker / calendar | `GtkCalendar` | `QCalendarWidget`, `QDateEdit` / `MonthGrid` | not present | |
| Date-time edit | — | `QDateTimeEdit` | not present | |
| Color chooser | `GtkColorDialog`, `GtkColorDialogButton` | `QColorDialog` / `ColorDialog` | not present | |
| Color swatch list | — | — | present | `settings.c accent_row` |
| Font chooser | `GtkFontDialog` | `QFontDialog`, `QFontComboBox` / `FontDialog` | not present | |
| File chooser (open) | `GtkFileDialog` | `QFileDialog` / `FileDialog` | present | `contacts.c` vCard browser: open only, one extension, inline |
| File chooser (save) | `GtkFileDialog` | `QFileDialog` | not present | |
| Folder chooser | `GtkFileDialog` select_folder | `QFileDialog` Directory / `FolderDialog` | not present | |
| App chooser | `GtkAppChooserButton` *(dep.)* | — | present | settings one-touch key picker |
| Image / thumbnail picker | — | — | present | `settings.c draw_walls` grid with a check badge |
| Rating stars | — | — | not present | Store will want it |
| Page indicator dots | `AdwCarouselIndicatorDots` | — / `PageIndicator` | present (shell) | `tiles.c tiles_dots`, home pages |
| Level bar (static amount) | `GtkLevelBar` | `QProgressBar` | present | `settings.c draw_about` storage/memory bars |

## 7. Lists and data views

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Simple list | `GtkListBox` | `QListWidget` / `ListView` | present | every app, inline |
| Virtualised list (draw visible rows only) | `GtkListView` | `QListView` / `ListView` | present | `settings.c draw_apps`, `messages.c`, `phone.c` skip offscreen rows |
| Row: icon tile + title + subtitle | `AdwActionRow` | `ItemDelegate` | present | `settings.c row()`. Messages, phone and contacts have their own |
| Row with chevron (opens a page) | `AdwActionRow` + suffix | — | present | settings "Developer menu" |
| Switch row | `AdwSwitchRow` | `SwitchDelegate` | present | clock alarm rows |
| Check / radio row | `GtkCheckButton` row | `CheckDelegate` / `RadioDelegate` | present | `settings.c choice()` |
| Slider row | — | — | present | `settings.c slider()` with icon, title, % value |
| Entry row | `AdwEntryRow` | — | present | APN, see above |
| Expander row | `AdwExpanderRow` | — | not present | |
| Button row | `AdwButtonRow` | — | present | "Add contact" row in phone |
| Key-value info row | `AdwActionRow` + subtitle | — | present | `settings.c draw_about` + `sysinfo.c` |
| Section header | `AdwPreferencesGroup` title | — / `section.delegate` | present | settings muted 15px headings |
| Separator | `GtkSeparator` | `QFrame::HLine` / `MenuSeparator`, `ToolSeparator` | present | `settings.c separator()`, others inline |
| Grid / icon view | `GtkGridView`, `GtkFlowBox` | `QListView` IconMode / `GridView` | present | wallpapers (apps), home icons + app menu (shell) |
| Tree view | `GtkTreeView` *(dep.)*, `GtkListView` + `GtkTreeListModel` | `QTreeView` / `TreeView` | not present | |
| Table / multi-column view | `GtkColumnView` | `QTableView` / `TableView` | present | stopwatch laps only (fixed columns, read-only) |
| Column headers | `GtkColumnView` header | `QHeaderView` / `HorizontalHeaderView` | not present | |
| Column (Miller) view | — | `QColumnView` | not present | |
| Multi-select list | `GtkMultiSelection` | ExtendedSelection | not present | |
| Drag to reorder | `GtkDragSource` + `GtkDropTarget` | `QDrag` / `DragHandler` | present (shell) | `home.c` drag, `tiles.c` edit. Apps: none |
| Swipe to dismiss | — | `SwipeDelegate` | present (shell) | shade notes, task cards |
| Swipe-to-reveal row actions | — | `SwipeDelegate` | not present | |
| Pull to refresh | — | — | not present | |
| Scroll bar (draggable) | `GtkScrollbar` | `QScrollBar` / `ScrollBar` | not present | |
| Scroll indicator (thin, fades) | overlay scrollbar | — / `ScrollIndicator` | present | `clock.c indicator()` only |
| Keyboard focus follows into view | built in | built in | present | per app (`move_focus`, `track`) |
| Lazy image loading with placeholder | — | `asynchronous` `Image` | present | wallpaper thumbs fade in over a placeholder tile |

## 8. Menus

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Popup / context menu | `GtkPopoverMenu` | `QMenu` / `Menu` | present (shell) | `home.c` long-press menu (up to 4 rows, disabled rows). Apps: none |
| Submenu | `GMenu` section/submenu | `QMenu::addMenu` | not present | |
| Check / radio menu items | stateful `GAction` | checkable `QAction` | not present | |
| Action sheet | `AdwAlertDialog` responses | — | present | `modal()` used that way (phone `contact_action`) |
| Softkeys (S60 left/right) | — | — | not present | JM's userland has them (`ui_set_softkeys`) |
| Options menu | — | — | not present | |
| Command palette | — | — | not present | |
| Action / shortcut objects | `GAction`, `GtkShortcutController` | `QAction`, `QShortcut` / `Action`, `Shortcut` | not present | keys are handled in each app's `app_key` |

## 9. Progress and status

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Progress bar (determinate) | `GtkProgressBar` | `QProgressBar` / `ProgressBar` | not present | only the static level bar above |
| Indeterminate / busy bar | pulse | `indeterminate: true` | not present | |
| Spinner | `GtkSpinner`, `AdwSpinner` | — / `BusyIndicator` | not present | apps show a "pending" icon or "Sending…" text |
| Circular / ring progress | — | — | present | `clock.c` timer ring of 60 dots |
| Progress dialog | — | `QProgressDialog` | not present | Store downloads will need it |
| Battery / signal / data indicators | — | — | present (shell) | `status.c` |
| Step indicator | — | — | not present | |

## 10. Media and graphics

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Icon (named / symbolic) | `GtkImage` icon-name | `QIcon` / `icon.name` | present | Material Icons code points, `icon()` |
| Image / picture | `GtkPicture`, `GtkImage` | `QLabel` pixmap / `Image` | present | `picture()` RGB with radius, `bitmap()` RGBA. PNG/JPEG/SVG loaders |
| Avatar | `AdwAvatar` | — | present | generic person icon on a tile (messages, phone). No photos or initials |
| Video player | `GtkVideo`, `GtkMediaControls` | `QVideoWidget` / `VideoOutput` | not present | |
| Camera viewfinder | — | `QVideoWidget` + `QCamera` / `VideoOutput` | present | `camera.c`, VideoCore display element |
| Drawing canvas | `GtkDrawingArea` | `QWidget::paintEvent` / `Canvas` | present | the `fill`/`text`/`icon` API is a canvas |
| GL area | `GtkGLArea` | `QOpenGLWidget` | present | apps are GLES already (libvcgl) |
| Charts | — | Qt Graphs / `QChartView` | not present | |
| Web view | WebKitGTK | `QWebEngineView` | not present | |
| Map | libshumate | Qt Location `Map` | not present | |

## 11. Navigation

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Back button | `AdwHeaderBar` back | — | present | header back bubble |
| Edge-swipe back | `AdwNavigationView` swipe | — | present (shell) | the shell sends Esc to the app (`ui.c` back bubble) |
| Tab bar (top) | `GtkNotebook`, `AdwTabBar`, `GtkStackSwitcher` | `QTabWidget`, `QTabBar` / `TabBar` | present | phone (icon + underline), clock (pill): 2 styles |
| View switcher (bottom bar on narrow screens) | `AdwViewSwitcherBar` | — | not present | |
| Sidebar navigation | `GtkStackSidebar`, `AdwSidebar` | `QListWidget` + stack | not present | |
| Breadcrumb / path bar | `GtkPathBar` (inside the file chooser) | — | not present | contacts shows the path as text only |

## 12. Feedback, state and look

| Element | GTK | Qt | yamashell | Where / notes |
|---|---|---|---|---|
| Keyboard focus ring | `:focus-visible` | `QFocusFrame` / `visualFocus` | present | two styles: `C_SELECT` fill on rows, white ring on buttons. Hidden after a touch |
| Pressed state | `:active` | `pressed` | present | `press` spring, per app |
| Disabled state | `:disabled` | `enabled` | present | 0.42 alpha, by convention |
| Validation error (shake + red text) | `.error` | — | present | `modal_error()` only |
| Haptic feedback | — | — | present | `haptics.c`. Neither toolkit has this |
| Accent colour theming | `AdwStyleManager` accent | `QPalette` / `Material.accent` | present | `config.h theme_accent`, live reload |
| Dark / light theme | `AdwStyleManager` | `QStyleHints::colorScheme` | not present | dark only |
| UI scale / DPI | `GDK_SCALE`, scale factor | `QT_SCALE_FACTOR` | present | `app_scale` (1.15–1.3) |
| Right-to-left layout | built in | `LayoutMirroring` | not present | |
| Accessibility (screen reader) | AT-SPI via `GtkAccessible` | `QAccessible` | not present | worth planning into ryui's API now |
| Translations | gettext | `QTranslator` / `qsTr` | not present | Settings has a language page, English only |
| Drag and drop between apps | `GtkDragSource` | `QDrag` | not present | the shell has the Wayland clipboard only |
| Rubber-band selection | `GtkGridView` | `QRubberBand` | not present | |

## 13. Phone-specific elements

These have no GTK or Qt widget. They are still part of the list because ryui has to carry them.

| Element | yamashell | Where / notes |
|---|---|---|
| Dialpad (0–9 * #) | present | `phone.c draw_page`, `call.c` in-call pad, `lock.c` PIN pad: 3 copies |
| Chat bubbles + delivery state | present | `messages.c draw_chat` |
| Composer bar (field + Send) | present | `messages.c` |
| Contact picker | present | `messages.c draw_picker` |
| Call screen (answer/decline, mute, speaker, keypad, hold) | present (shell) | `call.c` |
| Alarm ring screen (snooze/stop) | present (shell) | `alarm.c` |
| Lock screen + always-on clock | present (shell) | `lock.c` |
| Power menu | present (shell) | `powermenu.c` |
| Status bar | present (shell) | `status.c` |
| Notification shade + note list | present (shell) | `shade.c` |
| Quick-settings tiles, pages, edit mode | present (shell) | `tiles.c` |
| Home pages: icon grid + dock | present (shell) | `home.c` |
| Home widgets (flip clock, clock) + widget sheet | present (shell) | `home.c` |
| Remove bar / bin target while dragging | present (shell) | `home.c remove_bar` |
| App drawer with search | present (shell) | `ui.c` |
| Running apps cards | present (shell) | `tasks.c` |
| Home handle / gesture bar | present (shell) | `ui.c` |
| Sensor readouts (dev menu) | present | `devmenu.c` |

## Totals

| | GTK/Qt elements (sections 1–12) | present in apps | present only in the shell | not present |
|---|---|---|---|---|
| count | 189 | 86 | 17 | 86 |

## Stage 2 result (2026-12-10)

Every control, surface and label in the apps and the shell is now an `ry_` widget from `apps/common/widgets.h`, drawn by `widgets-app.c` in the apps and by `widgets-shell.c` into a shell layer, so the "*shell* only" marks above no longer limit the apps. Apps draw only content with the primitives (`ry_fill`, `ry_text`, `ry_picture`): the camera's viewfinder backdrop, the dev menu's tilt box. The shell keeps two content renderers of its own: the flip clock (`home.c`, it folds glyphs, `text_fold`) and notification images (`shade.c note_icon`, atlas pixels).

| Group | Widgets |
|---|---|
| Text | `ry_label`, `ry_label_fit`, `ry_label_tint` with the `ry_styles` table (`RY_T_*`), `ry_paragraph`, `ry_wrap`, `ry_display` |
| Surfaces | `ry_shape` (`B_TILE`, `B_ACCENT`, `B_DANGER`, `B_GO`, `B_SENT`, `B_CARD`, `B_GLASS`, `B_BUBBLE`, `B_FLAT`), `ry_card`, `ry_scrim`, `ry_veil`, `ry_backdrop`, `ry_select`, `ry_ring` |
| Buttons | `ry_button` (side by side, stacked when tall and narrow, label size by height) + `ry_button_width`, `ry_round`, `ry_key` / `ry_pad_*`, `ry_slide` (slide to act), `ry_toggle` (quick setting), `ry_badge` |
| Lists | `ry_list_begin` / `ry_list_row` (`struct ry_item`: icon, app bitmap or color swatch; check, switch, chevron or value tail), `ry_list_section`, `ry_list_note`, `ry_level`, `ry_cells`, `ry_hero`, `ry_thumb`, `ry_menu` |
| Values | `ry_slider`, `ry_meter`, `ry_switch`, `ry_check`, `ry_wheel_*`, `ry_dial`, `ry_roll_draw`, `ry_spinner`, `ry_dots`, `ry_indicator` |
| Input | `ry_field`, `ry_caret`, `ry_mask`, `ry_edge` (`field.c`, `modal.c`, `keyboard.c` are built on them) |
| Screens | `ry_header`, `ry_title`, `ry_tabs`, `ry_empty`, `ry_avatar`, `ry_bubble`, `ry_panel`, `ry_shutter`, `ry_handle` |

Translation: no caller measures text any more. Labels are cut with an ellipsis or wrapped to the room they get, and buttons that hold a label (`Add alarm`, `Save`, `End call`, `Snooze`, `Done`…) are sized with `ry_button_width`, so a longer word grows the button instead of spilling. The strings themselves are still English literals at the call sites. Weekday letters in the alarm editor are now strings, so they can hold any script.
