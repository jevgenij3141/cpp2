#include "icons.h"

#include <QFileInfo>
#include <QHash>
#include <algorithm>
#include <QStringList>

namespace {
const QHash<QString, const char *> systemIcons{
    {"folder", "folder"}, {"folder-open", "folder-open"}, {"new", "document-new-symbolic"},
    {"open", "folder-open-symbolic"}, {"save", "document-save-symbolic"}, {"cut", "edit-cut-symbolic"},
    {"copy", "edit-copy-symbolic"}, {"paste", "edit-paste-symbolic"}, {"find", "edit-find-symbolic"},
    {"format", "format-justify-left-symbolic"}, {"build", "preferences-system-symbolic"},
    {"run", "media-playback-start-symbolic"}, {"debug", "utilities-terminal-symbolic"},
    {"pause", "media-playback-pause-symbolic"}, {"stop", "media-playback-stop-symbolic"}, {"next", "go-next-symbolic"},
    {"down", "go-down-symbolic"}, {"up", "go-up-symbolic"}, {"close", "window-close-symbolic"},
    {"cancel", "process-stop-symbolic"}, {"float", "window-new-symbolic"}, {"add", "list-add-symbolic"},
    {"remove", "list-remove-symbolic"}, {"refresh", "view-refresh-symbolic"},
    {"terminal", "utilities-terminal-symbolic"}, {"document", "text-x-generic"}, {"image", "image-x-generic"}, {"audio", "audio-x-generic"},
    {"archive", "package-x-generic"}, {"binary", "application-x-executable"}
};

struct Color { double r, g, b; };
Color color(unsigned rgb) { return {(rgb >> 16 & 255) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0}; }
void source(cairo_t *cr, Color c) { cairo_set_source_rgb(cr, c.r, c.g, c.b); }

struct Palette {
    unsigned edge, blue, gold, paper, green;
    bool bevel, gloss;
};

Palette palette(const QString &pack) {
    if (pack == "Crystal SVG") return {0x274968, 0x58a9d7, 0xf2cb62, 0xe9f6ff, 0x54a576, true, true};
    if (pack == "Windows 95") return {0x24272c, 0x2959a0, 0xe2b44d, 0xf8f6e9, 0x3b8c58, false, false};
    if (pack == "Windows 98") return {0x263252, 0x377dc4, 0xf1bf59, 0xf5f8ff, 0x46a45b, true, false};
    if (pack == "Windows ME") return {0x21475b, 0x329cae, 0xffca60, 0xf0fbff, 0x3aab7f, true, true};
    if (pack == "Workshop 98") return {0x26373d, 0x367787, 0xe7ae52, 0xfcfaf2, 0x58864a, false, false};
    return {0x303c61, 0x447ec3, 0xf1bc59, 0xf5f8ff, 0x4a9c6d, true, true};
}

class Drawing {
public:
    Drawing(cairo_t *cr, Palette p) : cr_(cr), p_(p) {}

    void poly(std::initializer_list<std::pair<double, double>> points, unsigned fill) {
        auto it = points.begin();
        cairo_move_to(cr_, it->first, it->second);
        for (++it; it != points.end(); ++it) cairo_line_to(cr_, it->first, it->second);
        cairo_close_path(cr_);
        finish(fill);
    }

    void rect(double x, double y, double width, double height, unsigned fill) {
        cairo_rectangle(cr_, x, y, width, height);
        finish(fill);
    }

    void circle(double x, double y, double radius, unsigned fill) {
        cairo_arc(cr_, x, y, radius, 0, 6.2831853);
        finish(fill);
    }

    void line(std::initializer_list<std::pair<double, double>> points, unsigned stroke, double width = 1.8) {
        auto it = points.begin();
        cairo_move_to(cr_, it->first, it->second);
        for (++it; it != points.end(); ++it) cairo_line_to(cr_, it->first, it->second);
        source(cr_, color(stroke));
        cairo_set_line_width(cr_, width);
        cairo_stroke(cr_);
    }

    void sheet(int x, int y) {
        poly({{x+.0,y+.0},{x+9.,y+.0},{x+14.,y+5.},{x+14.,y+18.},{x+.0,y+18.}}, p_.paper);
        poly({{x+9.,y+.0},{x+9.,y+5.},{x+14.,y+5.}}, p_.blue);
    }

    void draw(const QString &role) {
        if (role.startsWith("ext:")) {
            fileBadge(role.mid(4));
        } else if (role == "folder" || role == "folder-open" || role == "open") {
            poly({{2.5,6.5},{8.5,6.5},{11,9},{21,9},{21,20},{2.5,20}}, p_.gold);
            if (role != "folder") poly({{2.5,20},{6.5,12.5},{23,12.5},{19.5,20}}, p_.gold);
            line({{4,10.5},{9,10.5}}, 0xfff1b7, 1);
        } else if (role == "save") {
            poly({{3,3},{18,3},{21,6},{21,21},{3,21}}, p_.blue);
            rect(6,3,10,6,p_.paper); rect(6,13,12,6,p_.paper);
            line({{13,4},{13,7}}, p_.edge, 1.5);
        } else if (role == "new" || role == "document" || role == "format") {
            sheet(5,3);
            for (int i = 0; i < 3; ++i) line({{8,12.+i*2.5},{i == 1 ? 14. : 16.,12.+i*2.5}}, p_.blue, 1);
            if (role == "new") cross(17,17,p_.green,false);
        } else if (role == "copy" || role == "paste" || role == "float") {
            if (role == "paste") { rect(4,4,15,17,p_.gold); rect(8,2,8,4,p_.paper); }
            else rect(3,4,13,13,p_.blue);
            if (role == "float") { rect(8,8,13,12,p_.paper); line({{9,11},{20,11}},p_.blue,2); }
            else sheet(8,5);
        } else if (role == "cut") {
            circle(6,17,3,p_.blue); circle(15,17,3,p_.blue);
            line({{8,14},{19,4}},p_.edge,2); line({{13,14},{5,4}},p_.edge,2);
        } else if (role == "terminal") {
            rect(3,4,18,15,p_.edge);
            line({{6,8},{9,11},{6,14}},0xf5f8ff,1.5);
            line({{11,14},{16,14}},0xf5f8ff,1.5);
        } else if (role == "git-conflict") {
            poly({{12,2},{23,21},{1,21}}, 0xcf2638);
            line({{12,8},{12,14}}, 0xffffff, 2.5);
            circle(12,18,1.3,0xffffff);
        } else if (role == "git-branch") {
            line({{7,6},{7,19}},p_.edge,2);
            line({{7,14},{17,9},{17,6}},p_.edge,2);
            circle(7,5,3,p_.blue);
            circle(17,5,3,p_.green);
            circle(7,19,3,p_.blue);
        } else if (role == "find") {
            line({{14,14},{21,21}},p_.edge,4); circle(10,10,6,p_.blue); circle(10,10,3.2,p_.paper);
        } else if (role == "run" || role == "next") {
            poly({{6,4},{20,12},{6,20}}, role == "run" ? p_.green : p_.blue);
        } else if (role == "pause" || role == "stop") {
            if (role == "pause") { rect(6,5,4,14,p_.gold); rect(14,5,4,14,p_.gold); }
            else rect(5,5,14,14,0xbb4b52);
        } else if (role == "up" || role == "down") {
            if (role == "down") { cairo_translate(cr_,24,24); cairo_rotate(cr_,3.14159265); }
            poly({{12,3},{21,12},{16,12},{16,20},{8,20},{8,12},{3,12}},p_.blue);
        } else if (role == "build") {
            poly({{4,17},{13,8},{16,11},{7,21}}, p_.gold);
            poly({{10,5},{14,2},{22,10},{18,14}}, p_.blue);
        } else if (role == "debug") {
            line({{4,6},{20,19}},p_.edge); line({{4,19},{20,6}},p_.edge);
            line({{3,12},{21,12}},p_.edge); circle(12,12,6,p_.green);
            line({{12,7},{12,17}},p_.edge,1);
        } else if (role == "close" || role == "cancel" || role == "add" || role == "remove") {
            cross(12,12,role == "add" ? p_.green : 0xb84a51,role == "close" || role == "cancel", role == "remove");
        } else if (role == "image") {
            rect(3,5,18,14,p_.blue); circle(16,9,2,p_.gold);
            poly({{4,18},{9,10},{16,18}},p_.green);
        } else if (role == "audio" || role == "archive" || role == "binary") {
            fileBadge(role == "audio" ? "AUD" : role == "archive" ? "ZIP" : "BIN");
        } else if (role == "refresh") {
            source(cr_,color(p_.blue)); cairo_set_line_width(cr_,3);
            cairo_arc(cr_,11,12,6,0.2,5.2); cairo_stroke(cr_);
            poly({{13,3},{21,7},{14,11}},p_.green);
        } else {
            circle(12,12,8,p_.blue);
            display("?", 12, 16, 12);
        }
    }

private:
    void cross(int x, int y, unsigned fill, bool diagonal, bool minus = false) {
        circle(x,y,6,fill);
        if (diagonal) {
            line({{x-2.5,y-2.5},{x+2.5,y+2.5}},0xffffff,1.5);
            line({{x+2.5,y-2.5},{x-2.5,y+2.5}},0xffffff,1.5);
        } else {
            line({{x-3.,y+.0},{x+3.,y+.0}},0xffffff,1.5);
            if (!minus) line({{x+.0,y-3.},{x+.0,y+3.}},0xffffff,1.5);
        }
    }

    void fileBadge(const QString &ext) {
        static const QHash<QString, unsigned> labels{
            {"C++",0x284eaf},{"H++",0x6949a2},{"C",0x244d8e},{"H",0x63528d},
            {"PHP",0x61469d},{"JS",0x725300},{"TS",0x1e5aa7},{"HTML",0xa13626},
            {"CSS",0x6b398f},{"PY",0x225c74},{"JAVA",0xa54b2a},{"RS",0x80401e},
            {"GO",0x12657d},{"SH",0x386348},{"JSON",0x685828},{"YAML",0x9b3554},
            {"XML",0x7c4c2e},{"MD",0x435b82},{"GL",0x794384},{"VK",0x963d46},
            {"CMAKE",0x356d60},{"TXT",0x505a68},
        };
        sheet(5,2);
        rect(2,11,20,10,labels.value(ext,0x485e71));
        display(ext.toUtf8(),12,18.5,ext.size() > 4 ? 4.6 : ext.size() > 3 ? 5.6 : 7);
    }

    void display(const QByteArray &text, double x, double y, double size) {
        cairo_select_font_face(cr_,"sans-serif",CAIRO_FONT_SLANT_NORMAL,CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr_,size);
        cairo_text_extents_t extent;
        cairo_text_extents(cr_,text.constData(),&extent);
        source(cr_,color(0xffffff));
        cairo_move_to(cr_,x-extent.x_advance/2,y);
        cairo_show_text(cr_,text.constData());
    }

    void finish(unsigned rgb) {
        const auto base = color(rgb);
        if (p_.bevel) {
            auto *gradient = cairo_pattern_create_linear(0,2,0,22);
            const double highlight = p_.gloss ? 0.46 : 0.22;
            cairo_pattern_add_color_stop_rgb(gradient,0,base.r+(1-base.r)*highlight,
                base.g+(1-base.g)*highlight,base.b+(1-base.b)*highlight);
            cairo_pattern_add_color_stop_rgb(gradient,1,base.r*.79,base.g*.79,base.b*.79);
            cairo_set_source(cr_,gradient);
            cairo_pattern_destroy(gradient);
        } else source(cr_,base);
        cairo_fill_preserve(cr_);
        source(cr_,color(p_.edge));
        cairo_set_line_width(cr_,1);
        cairo_stroke(cr_);
    }

    cairo_t *cr_;
    Palette p_;
};

GdkTexture *makeTexture(const QString &role, const QString &pack, int size) {
    if (pack == "Crystal SVG" && !role.startsWith("ext:")) {
        const auto path = "/org/classiccpp/assets/crystal/" + role.toUtf8() + ".png";
        if (auto *pixbuf = gdk_pixbuf_new_from_resource_at_scale(path.constData(), size, size, TRUE, nullptr)) {
            auto *bytes = gdk_pixbuf_read_pixel_bytes(pixbuf);
            const auto format = gdk_pixbuf_get_has_alpha(pixbuf) ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8;
            auto *texture = gdk_memory_texture_new(gdk_pixbuf_get_width(pixbuf), gdk_pixbuf_get_height(pixbuf),
                format, bytes, gdk_pixbuf_get_rowstride(pixbuf));
            g_bytes_unref(bytes);
            g_object_unref(pixbuf);
            return texture;
        }
    }
    auto *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,size,size);
    auto *cr = cairo_create(surface);
    cairo_scale(cr,size/24.0,size/24.0);
    cairo_set_antialias(cr,pack == "Windows 95" || pack == "Workshop 98" ? CAIRO_ANTIALIAS_NONE : CAIRO_ANTIALIAS_DEFAULT);
    Drawing(cr,palette(pack)).draw(role);
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    auto *bytes = g_bytes_new(cairo_image_surface_get_data(surface),stride*size);
    auto *result = gdk_memory_texture_new(size,size,GDK_MEMORY_DEFAULT,bytes,stride);
    g_bytes_unref(bytes);
    cairo_surface_destroy(surface);
    return result;
}

void update(GtkImage *image, const QString &role, const QString &pack) {
    const int size = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(image), "workbench-icon-size"));
    int displayedSize = size;
    if (pack == "Workshop 98") {
        displayedSize = std::min(size, 16);
        for (auto *parent = gtk_widget_get_parent(GTK_WIDGET(image)); parent; parent = gtk_widget_get_parent(parent)) {
            if (gtk_widget_has_css_class(parent, "main-toolbar") || gtk_widget_has_css_class(parent, "project-rail")) {
                displayedSize = size;
                break;
            }
        }
    }
    gtk_image_set_pixel_size(image, displayedSize);
    if (pack == "System" && role != "git-branch" && role != "git-conflict" && !role.startsWith("ext:")) {
        gtk_image_set_from_icon_name(image,systemIcons.value(role,"text-x-generic"));
        return;
    }
    auto *texture = makeTexture(role, pack, gtk_image_get_pixel_size(image));
    gtk_image_set_from_paintable(image,GDK_PAINTABLE(texture));
    g_object_unref(texture);
}
}

namespace icons {
GIcon *menuIcon(const QString &role, const QString &pack) {
    auto *texture = makeTexture(role, pack, 16);
    auto *bytes = gdk_texture_save_to_png_bytes(texture);
    auto *icon = g_bytes_icon_new(bytes);
    g_bytes_unref(bytes);
    g_object_unref(texture);
    return icon;
}

GtkWidget *image(const QString &role, const QString &pack, int size) {
    auto *widget = gtk_image_new();
    g_object_set_data(G_OBJECT(widget), "workbench-icon-size", GINT_TO_POINTER(size));
    setRole(GTK_IMAGE(widget),role,pack);
    return widget;
}

void setRole(GtkImage *image, const QString &role, const QString &pack) {
    g_object_set_data_full(G_OBJECT(image),"workbench-icon",g_strdup(role.toUtf8().constData()),g_free);
    update(image,role,pack);
}

void refresh(GtkWidget *root, const QString &pack) {
    if (GTK_IS_IMAGE(root)) {
        const auto *role = static_cast<const char *>(g_object_get_data(G_OBJECT(root),"workbench-icon"));
        if (role) update(GTK_IMAGE(root),QString::fromUtf8(role),pack);
    }
    for (auto *child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        refresh(child,pack);
}

QString fileRole(const QString &name) {
    const auto lower = name.toLower();
    if (lower.endsWith(".cwform")) return "ext:UI";
    if (lower == "cmakelists.txt") return "ext:CMAKE";
    if (lower == "makefile" || lower == "gnumakefile") return "ext:MAKE";
    if (lower.startsWith(".git")) return "ext:GIT";
    if (lower == ".clang-format" || lower == ".clangd") return "ext:CFG";
    const auto ext = QFileInfo(lower).suffix();
    static const QHash<QString, QString> roles{
        {"cpp","C++"},{"cc","C++"},{"cxx","C++"},{"c++","C++"},{"ixx","C++"},{"cppm","C++"},
        {"hpp","H++"},{"hh","H++"},{"hxx","H++"},{"ipp","H++"},{"tpp","H++"},
        {"php","PHP"},{"phtml","PHP"},{"js","JS"},{"mjs","JS"},{"cjs","JS"},{"jsx","JSX"},
        {"ts","TS"},{"tsx","TSX"},{"html","HTML"},{"htm","HTML"},{"css","CSS"},{"scss","CSS"},
        {"py","PY"},{"java","JAVA"},{"kt","KT"},{"rs","RS"},{"go","GO"},{"sh","SH"},{"bash","SH"},
        {"json","JSON"},{"yaml","YAML"},{"yml","YAML"},{"xml","XML"},{"md","MD"},{"txt","TXT"},
        {"vert","GL"},{"frag","GL"},{"glsl","GL"},{"comp","GL"},{"spv","VK"},{"cmake","CMAKE"}
    };
    if (auto found = roles.constFind(ext); found != roles.cend()) return "ext:" + *found;
    if (QStringList{"png","jpg","jpeg","gif","webp","bmp","svg","ico","tiff","avif"}.contains(ext)) return "image";
    if (QStringList{"wav","mp3","ogg","flac","aac","m4a","opus"}.contains(ext)) return "audio";
    if (QStringList{"zip","tar","gz","xz","bz2","zst","7z","rar"}.contains(ext)) return "archive";
    if (QStringList{"exe","so","a","o","elf","bin","dll"}.contains(ext)) return "binary";
    const auto badge = ext.left(4).toUpper();
    if (!badge.isEmpty() && std::all_of(badge.begin(),badge.end(),[](QChar c) { return c.isLetterOrNumber(); }))
        return "ext:" + badge;
    return "document";
}
}
