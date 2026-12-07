#include "window.h"
#include "widgets.h"
#include "icons.h"

namespace {
constexpr const char *themes[]{"System", "Light", "Dark", "Classic", "XP", "Pascal", "Workshop 98", nullptr};

constexpr const char *iconPacks[]{"Theme Default", "System", "Crystal SVG", "Windows 95", "Windows 98", "Windows ME",
                                 "Workshop 98", nullptr};

#ifdef Q_OS_WIN
constexpr const char *defaultEditorFont = "Consolas";
#else
constexpr const char *defaultEditorFont = "";
#endif

constexpr const char *treeStyle = R"(
.form-canvas { background-color: alpha(currentColor, 0.06); }
.form-control { outline: 1px dashed alpha(currentColor, 0.30); outline-offset: -1px; }
.form-control.chosen { outline: 2px solid #3888dd; outline-offset: -1px; }
.form-resizer { opacity: 0; }
.form-control.chosen .form-resizer { opacity: 1; background: #3888dd; border: 1px solid #dfeeff; }
.project-tree { padding: 4px 8px; }
button { border-radius: 0; }
.workbench-toolbar, .workbench-status { margin: 5px; }
.workbench-toolbar.debug-toolbar { margin: 4px; }
.project-rail { margin: 3px; }
.code-minimap { border-left: 1px solid alpha(currentColor, 0.30); }
.classic-panel-header { padding: 1px 4px; }
.classic-panel-header > button { min-height: 0; padding: 2px 6px; }
.sidebar-section-header > button { min-width: 16px; padding-left: 3px; padding-right: 3px; }
.project-rail > button {
    background: transparent;
    border-color: transparent;
    box-shadow: none;
}
.project-rail > button:hover { background-color: alpha(currentColor, 0.14); }
.project-rail > button:not(:checked) > image { opacity: 0.72; }
.project-search-file {
    background-color: alpha(currentColor, 0.07);
    padding: 4px 6px;
}
button.merge-choice {
    min-height: 0;
    min-width: 0;
    padding: 2px 6px;
    font: bold 9pt sans-serif;
    color: #ffffff;
    border: 0;
    box-shadow: none;
    text-shadow: none;
}
button.merge-current { background: #21663d; }
button.merge-incoming { background: #a12635; }
button.merge-current:hover { background: #2e7d4d; }
button.merge-incoming:hover { background: #bf3546; }
.workbench-toolbar > button:not(:hover):not(:active):not(:focus-visible),
.workbench-toolbar > button:disabled {
    background: transparent;
    border-color: transparent;
    box-shadow: none;
}
.project-tree button.project-file { min-height: 24px; padding: 3px 6px 3px 25px; border-color: transparent; background: transparent; box-shadow: none; }
.project-tree .project-folder > box > title { padding: 3px 5px; min-height: 24px; }
.project-tree .project-folder > box > title > expander {
    min-width: 12px;
    min-height: 12px;
    margin: 5px 3px 5px 0;
    border: 1px solid alpha(currentColor, 0.52);
    border-radius: 2px;
    -gtk-icon-source: -gtk-icontheme("list-add-symbolic");
    -gtk-icon-size: 10px;
    -gtk-icon-transform: none;
}
.project-tree .project-folder > box > title > expander:checked {
    -gtk-icon-source: -gtk-icontheme("list-remove-symbolic");
}
.project-tree .project-branch { border-left: 1px solid alpha(currentColor, 0.22); padding-left: 4px; }
.project-tree button.current-file { background: alpha(currentColor, 0.14); font-weight: bold; }
.project-tree button.project-file:hover { background: alpha(currentColor, 0.10); }
.project-tree .project-selected, .project-tree button.project-selected {
    background: alpha(currentColor, 0.20);
}
.project-tree .project-name-entry { margin: 2px 6px 2px 16px; }
)";

constexpr const char *xpStyle = R"(
window, window.background, menubar, notebook, notebook > header {
    background-color: #ece9da;
    color: #1f3450;
}
button {
    background: linear-gradient(to bottom, #ffffff, #e5edf8);
    border: 1px solid #7896be;
    color: #1f3450;
}
button:hover { background: linear-gradient(to bottom, #ffffff, #cbdffb); border-color: #4c7cb4; }
button:active { background: #c5d9f4; }
button:disabled { color: #727f8c; background: #e6e8eb; }
notebook tab:checked { background: #fffaf0; box-shadow: inset 0 2px #d59331; }
menubar > item:hover, row:selected { background-color: #316fc0; color: #ffffff; }
popover > contents, textview, textview text, list, entry { background-color: #fffefa; color: #1f3450; }
textview text selection { background-color: #316fc0; color: #ffffff; }
paned > separator { background-color: #c6cbd0; }
)";

constexpr const char *classicStyle = R"(
window, window.background, menubar, notebook, notebook > header {
    background-color: #dcd9cc;
    color: #222939;
}
button, menubar > item, notebook tab {
    border-radius: 0;
    color: #222939;
}
button, notebook tab {
    background: #e4e1d6;
    border: 1px solid;
    border-color: #fffdf3 #878477 #878477 #fffdf3;
    box-shadow: none;
}
button:hover { background: #eeebdf; }
button:active { background: #cbc8bb; border-color: #878477 #fffdf3 #fffdf3 #878477; }
button:disabled { color: #6c6c65; background: #d9d6ca; }
menubar > item:hover, row:selected {
    background-color: #293d83;
    color: #ffffff;
}
popover > contents, textview, textview text, list, entry {
    color: #222939;
    background-color: #fffdf5;
}
textview text selection { background-color: #304891; color: #ffffff; }
paned > separator { background-color: #b9b6a8; }
)";
constexpr const char *pascalStyle = R"(
window, window.background, menubar, notebook > header {
    background-color: #111b46;
    color: #d7edff;
}
menubar > item:hover, menubar > item:selected {
    background-color: #8fe6ed;
    color: #101943;
}
button { background-color: #243b74; color: #e3f6ff; border-color: #5679a0; }
button:hover { background-color: #35598e; }
notebook tab:checked { box-shadow: inset 0 -2px #8fe6ed; color: #fff272; }
textview.code-editor, textview.code-editor text,
textview.workbench-terminal, textview.workbench-terminal text {
    background-color: #07196b;
    color: #e8f4ff;
    caret-color: #fff272;
}
textview.code-editor text selection, textview.workbench-terminal text selection {
    background-color: #8fe6ed;
    color: #101943;
}
paned > separator { background-color: #456596; }
)";

constexpr const char *workshopStyle = R"(
window, window.background, menubar, notebook, notebook > header {
    background: #d4d0c8;
    color: #212121;
}
menubar { border-bottom: 1px solid #969188; box-shadow: none; }
menubar.opaque-menu-popups > item:nth-child(n) {
    background-image: none;
    padding-left: 10px;
}
.workbench-status, .classic-panel-header, .project-tree, .debug-toolbar, notebook tab {
    font-size: 9pt;
}
.main-toolbar {
    background: #d4d0c8;
    border: 0;
    box-shadow: none;
}
.main-toolbar-divider {
    min-height: 1px;
    background: #969188;
    border: 0;
    box-shadow: none;
}
.workbench-toolbar.debug-toolbar {
    margin: 1px 2px;
    padding: 1px 2px;
    background: #d4d0c8;
    border: 1px solid;
    border-color: #ffffff #969188 #969188 #ffffff;
}
button, notebook tab, dropdown > button {
    background: #d4d0c8;
    color: #212121;
    border: 1px solid;
    border-color: #ffffff #8c877e #8c877e #ffffff;
    box-shadow: none;
}
button:hover { background: #e7e3db; }
button:active, button:checked, .project-rail > button:checked {
    background: #c5c0b6;
    border-color: #8c877e #ffffff #ffffff #8c877e;
}
button:disabled { color: #5d606b; }
.debug-toolbar > button, .classic-panel-header > button,
notebook tab button.flat { padding: 1px 3px; min-height: 0; min-width: 0; }
.main-toolbar > separator {
    min-width: 1px;
    margin: 2px 1px;
    background: #969188;
    box-shadow: none;
}
.main-toolbar .build-configuration {
    background: #ffffff;
    color: #212121;
    opacity: 1;
    padding: 0 5px;
    border: 1px solid;
    border-color: #969188;
}
.classic-panel-header { padding: 0 3px; }
.project-tree { padding: 1px 2px; }
.project-tree button.project-file { min-height: 16px; padding: 0 3px 0 13px; }
.project-tree .project-folder > box > title { min-height: 16px; padding: 0 2px; }
.project-tree .project-folder > box > title > expander { margin: 3px 2px 3px 0; min-width: 9px; min-height: 9px; }
.project-tree .project-branch { padding-left: 2px; }
notebook > header { padding: 0 2px; }
notebook > header > tabs { margin: 0; min-height: 18px; }
notebook tab { min-height: 0; padding: 1px 5px; margin: 0; }
notebook tab:checked {
    background: #ffffff;
    color: #203b81;
    box-shadow: inset 0 2px #586db0;
}
popover > contents, .project-rail, list, entry {
    background: #e6e3de;
    color: #212121;
}
.project-tree { background: #ffffff; color: #212121; }
menubar > item:hover, popover modelbutton:hover, row:selected {
    background: #2e488f;
    color: #ffffff;
}
textview.code-editor, textview.code-editor text,
textview.code-minimap, textview.code-minimap text {
    background: #ffffff;
    color: #000000;
    caret-color: #000000;
}
textview.code-editor text selection {
    background: #cce8ff;
    color: #000000;
}
.code-gutter { background: #ffffff; color: #066555; }
textview.workbench-terminal, textview.workbench-terminal text,
textview.workbench-build-log, textview.workbench-build-log text {
    background: #f5f5f5;
    color: #212121;
}
.workbench-editor-frame {
    border: 1px solid;
    border-color: #a0a0a0 #ffffff #ffffff #a0a0a0;
}
.workbench-status {
    background: #d4d0c8;
    box-shadow: inset 0 1px #fafafa;
    margin: 0 2px;
    padding: 1px 3px;
}
paned > separator { background: #a7a29a; margin: 0; padding: 0; }
paned.horizontal > separator { min-width: 4px; }
paned.vertical > separator { min-height: 4px; }
scrollbar { background: #e6e3de; }
scrollbar slider { background: #a7a29a; border-radius: 0; }
)";

QByteArray panelHeaderStyle(const QString &theme) {
    const char *start = "alpha(currentColor, 0.15)";
    const char *end = "alpha(currentColor, 0.04)";
    const char *text = "inherit";
    if (theme == "Light") {
        start = "#d7e5f4"; end = "#f3f6fa"; text = "#223753";
    } else if (theme == "Dark") {
        start = "#344658"; end = "#272c35"; text = "#eff5fc";
    } else if (theme == "Classic") {
        start = "#273976"; end = "#6179a5"; text = "#ffffff";
    } else if (theme == "XP") {
        start = "#2156a4"; end = "#397dc3"; text = "#ffffff";
    } else if (theme == "Pascal") {
        start = "#264789"; end = "#111b46"; text = "#a6efff";
    } else if (theme == "Workshop 98") {
        start = "#304687"; end = "#5b70ad"; text = "#ffffff";
    }
    return QString(".classic-panel-header { background-image: linear-gradient(to right, %1, %2);"
                   " color: %3; }\n").arg(start, end, text).toUtf8();
}

}

void Window::applyAppearance() {
    const auto theme = projectValue("appearance/theme", "System").toString();
    auto *display = gtk_widget_get_display(window_);
    auto *gtkSettings = gtk_settings_get_for_display(display);
    if (theme == "System") {
        gtk_settings_reset_property(gtkSettings, "gtk-theme-name");
        gtk_settings_reset_property(gtkSettings, "gtk-application-prefer-dark-theme");
    } else {
        g_object_set(gtkSettings, "gtk-theme-name", "Adwaita",
                     "gtk-application-prefer-dark-theme", (theme == "Dark" || theme == "Pascal"), nullptr);
    }
    if (!appearanceStyle_) {
        appearanceStyle_ = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(appearanceStyle_),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    const int size = qBound(8, projectValue("appearance/editorFontSize", 11).toInt(), 28);
    auto family = projectValue("appearance/editorFontFamily").toString();
    if (family.isEmpty()) family = QString::fromLatin1(defaultEditorFont);
    family.remove(QChar::Null);
    family.replace('\\', "\\\\").replace('"', "\\\"").replace('\n', ' ').replace('\r', ' ').replace('\f', ' ');
    const auto fontFamilies = family.isEmpty() ? QStringLiteral("monospace") : QString("\"%1\", monospace").arg(family);
    auto css = QString("textview.code-editor { font-family: %1; font-size: %2pt; }\n").arg(fontFamilies).arg(size).toUtf8();
    if (theme == "Classic") css += classicStyle;
    if (theme == "XP") css += xpStyle;
    if (theme == "Pascal") css += pascalStyle;
    css += treeStyle;
    if (theme == "Workshop 98") css += workshopStyle;
    css += panelHeaderStyle(theme);
    gtk_css_provider_load_from_string(appearanceStyle_, css.constData());
    const auto lineNumbers = projectValue("appearance/lineNumbers", true).toBool();
    const auto minimap = projectValue("appearance/minimap", true).toBool();
    const bool workshop = theme == "Workshop 98";
    gtk_notebook_set_tab_pos(GTK_NOTEBOOK(outputTabs_), workshop ? GTK_POS_BOTTOM : GTK_POS_TOP);
    for (auto *item = gtk_widget_get_first_child(mainToolbar_); item; item = gtk_widget_get_next_sibling(item)) {
        if (!GTK_IS_BUTTON(item)) continue;
        auto *caption = gtk_widget_get_last_child(gtk_button_get_child(GTK_BUTTON(item)));
        if (GTK_IS_LABEL(caption)) gtk_widget_set_visible(caption, !workshop);
    }
    for (const auto &editor : editors_) {
        editor->setLineNumbers(lineNumbers);
        editor->setMinimapVisible(minimap);
        editor->setTheme(theme);
    }
    const auto choice = projectValue("appearance/iconPack", "Theme Default").toString();
    const auto pack = choice == "Theme Default" ? (theme == "Workshop 98" ? theme : QStringLiteral("System")) : choice;
    if (iconPack_ != pack) {
        const bool updateMenus = iconPack_ == "Workshop 98" || pack == "Workshop 98";
        iconPack_ = pack;
        icons::refresh(window_, iconPack_);
        for (const auto &panel : panels_)
            if (panel.floating) icons::refresh(panel.floating, iconPack_);
        if (updateMenus) updateMenuIcons();
    }
}

void Window::appearanceSettings() {
    using namespace widgets;
    auto *form = box(GTK_ORIENTATION_VERTICAL, 9);
    auto *theme = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(themes));
    const auto savedTheme = projectValue("appearance/theme", "System").toString();
    for (guint i = 0; themes[i]; ++i) {
        if (savedTheme == QLatin1String(themes[i])) {
            gtk_drop_down_set_selected(theme, i);
            break;
        }
    }
    append(form, label("Theme"));
    append(form, GTK_WIDGET(theme));
    auto *pack = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(iconPacks));
    const auto savedPack = projectValue("appearance/iconPack", "Theme Default").toString();
    for (guint i = 0; iconPacks[i]; ++i) {
        if (savedPack == QLatin1String(iconPacks[i])) {
            gtk_drop_down_set_selected(pack, i);
            break;
        }
    }
    append(form, label("Icon set"));
    append(form, GTK_WIDGET(pack));
    g_signal_connect_object(theme, "notify::selected", G_CALLBACK(+[](GtkDropDown *theme, GParamSpec *, GtkDropDown *pack) {
        auto *choice = gtk_drop_down_get_selected_item(theme);
        auto *icons = gtk_drop_down_get_selected_item(pack);
        if (choice && icons && g_str_equal(gtk_string_object_get_string(GTK_STRING_OBJECT(choice)), "Workshop 98") &&
            g_str_equal(gtk_string_object_get_string(GTK_STRING_OBJECT(icons)), "System"))
            gtk_drop_down_set_selected(pack, 0);
    }), pack, G_CONNECT_DEFAULT);

    PangoFontFamily **installedFonts = nullptr;
    int fontCount = 0;
    pango_context_list_families(gtk_widget_get_pango_context(window_), &installedFonts, &fontCount);
    QStringList families;
    for (int i = 0; i < fontCount; ++i)
        families.append(QString::fromUtf8(pango_font_family_get_name(installedFonts[i])));
    g_free(installedFonts);
    families.sort(Qt::CaseInsensitive);
    auto *fontList = gtk_string_list_new(nullptr);
    gtk_string_list_append(fontList, "Default");
    for (const auto &family : families) gtk_string_list_append(fontList, family.toUtf8().constData());
    auto *fontName = gtk_property_expression_new(GTK_TYPE_STRING_OBJECT, nullptr, "string");
    auto *family = GTK_DROP_DOWN(gtk_drop_down_new(G_LIST_MODEL(fontList), fontName));
    gtk_drop_down_set_enable_search(family, TRUE);
    const auto savedFamily = projectValue("appearance/editorFontFamily").toString();
    gtk_drop_down_set_selected(family, guint(families.indexOf(savedFamily) + 1));
    gtk_accessible_update_property(GTK_ACCESSIBLE(family), GTK_ACCESSIBLE_PROPERTY_LABEL, "Editor font family", -1);
    append(form, label("Editor font family"));
    append(form, GTK_WIDGET(family));

    append(form, label("Editor font size (pt)"));
    auto *font = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(8, 28, 1));
    gtk_spin_button_set_value(font, projectValue("appearance/editorFontSize", 11).toInt());
    append(form, GTK_WIDGET(font));
    auto *numbers = GTK_CHECK_BUTTON(gtk_check_button_new_with_label("Show line numbers"));
    gtk_check_button_set_active(numbers, projectValue("appearance/lineNumbers", true).toBool());
    append(form, GTK_WIDGET(numbers));
    auto *minimap = GTK_CHECK_BUTTON(gtk_check_button_new_with_label("Show code minimap"));
    gtk_check_button_set_active(minimap, projectValue("appearance/minimap", true).toBool());
    append(form, GTK_WIDGET(minimap));
    modal(GTK_WINDOW(window_), "Appearance", form, {{"_Cancel", GTK_RESPONSE_CANCEL}, {"_Apply", GTK_RESPONSE_ACCEPT}},
        [this, theme, pack, family, font, numbers, minimap](int response) {
            if (response != GTK_RESPONSE_ACCEPT) return;
            const auto index = gtk_drop_down_get_selected(theme);
            if (index < G_N_ELEMENTS(themes) - 1) setProjectValue("appearance/theme", QString::fromLatin1(themes[index]));
            const auto selectedPack = gtk_drop_down_get_selected(pack);
            if (selectedPack < G_N_ELEMENTS(iconPacks) - 1)
                setProjectValue("appearance/iconPack", QString::fromLatin1(iconPacks[selectedPack]));
            const auto selectedFamily = gtk_drop_down_get_selected(family);
            auto *selectedFont = gtk_drop_down_get_selected_item(family);
            setProjectValue("appearance/editorFontFamily", selectedFamily && selectedFont
                ? QString::fromUtf8(gtk_string_object_get_string(GTK_STRING_OBJECT(selectedFont))) : QString{});
            setProjectValue("appearance/editorFontSize", gtk_spin_button_get_value_as_int(font));
            setProjectValue("appearance/lineNumbers", gtk_check_button_get_active(numbers) != FALSE);
            setProjectValue("appearance/minimap", gtk_check_button_get_active(minimap) != FALSE);
            applyAppearance();
        }, 370);
}
