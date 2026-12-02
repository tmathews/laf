// LAF Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "dlgs/file_dialog.h"

#include "base/fs.h"
#include "base/hex.h"
#include "base/log.h"

#include <dbus/dbus.h>

#if LAF_DLGS_WAYLAND
  #include "xdg-foreign-unstable-v2-client-protocol.h"
  #include <wayland-client.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace dlgs {

namespace {

const char* const kPortalService = "org.freedesktop.portal.Desktop";
const char* const kPortalPath = "/org/freedesktop/portal/desktop";
const char* const kFileChooserIface = "org.freedesktop.portal.FileChooser";
const char* const kRequestIface = "org.freedesktop.portal.Request";

struct MessageDeleter {
  void operator()(DBusMessage* msg) const
  {
    if (msg)
      dbus_message_unref(msg);
  }
};
using MessagePtr = std::unique_ptr<DBusMessage, MessageDeleter>;

struct ConnectionDeleter {
  void operator()(DBusConnection* conn) const
  {
    if (conn) {
      dbus_connection_close(conn);
      dbus_connection_unref(conn);
    }
  }
};
using ConnectionPtr = std::unique_ptr<DBusConnection, ConnectionDeleter>;

// ---------------------------------------------------------------------
// Builders for the a{sv} options of the FileChooser methods

class Options {
public:
  explicit Options(DBusMessageIter* args)
  {
    dbus_message_iter_open_container(args, DBUS_TYPE_ARRAY, "{sv}", &m_dict);
    m_parent = args;
  }

  void close() { dbus_message_iter_close_container(m_parent, &m_dict); }

  void addString(const char* key, const std::string& value)
  {
    DBusMessageIter entry, variant;
    openEntry(key, "s", entry, variant);
    const char* v = value.c_str();
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &v);
    closeEntry(entry, variant);
  }

  void addBool(const char* key, const bool value)
  {
    DBusMessageIter entry, variant;
    openEntry(key, "b", entry, variant);
    const dbus_bool_t v = (value ? TRUE : FALSE);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &v);
    closeEntry(entry, variant);
  }

  // A null-terminated byte string (file names are bytes, not UTF-8)
  void addByteString(const char* key, const std::string& value)
  {
    DBusMessageIter entry, variant, array;
    openEntry(key, "ay", entry, variant);
    dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "y", &array);
    const char* data = value.c_str();
    dbus_message_iter_append_fixed_array(&array, DBUS_TYPE_BYTE, &data, int(value.size() + 1));
    dbus_message_iter_close_container(&variant, &array);
    closeEntry(entry, variant);
  }

  // A filter is (name, [(0, "*.glob"), ...])
  struct Filter {
    std::string name;
    std::vector<std::string> globs;
  };

  void addFilters(const std::vector<Filter>& filters)
  {
    DBusMessageIter entry, variant, array;
    openEntry("filters", "a(sa(us))", entry, variant);
    dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "(sa(us))", &array);
    for (const auto& filter : filters)
      appendFilter(&array, filter);
    dbus_message_iter_close_container(&variant, &array);
    closeEntry(entry, variant);
  }

  void addCurrentFilter(const Filter& filter)
  {
    DBusMessageIter entry, variant;
    openEntry("current_filter", "(sa(us))", entry, variant);
    appendFilter(&variant, filter);
    closeEntry(entry, variant);
  }

private:
  void openEntry(const char* key, const char* sig, DBusMessageIter& entry, DBusMessageIter& variant)
  {
    dbus_message_iter_open_container(&m_dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, sig, &variant);
  }

  void closeEntry(DBusMessageIter& entry, DBusMessageIter& variant)
  {
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(&m_dict, &entry);
  }

  static void appendFilter(DBusMessageIter* parent, const Filter& filter)
  {
    DBusMessageIter strct, patterns;
    dbus_message_iter_open_container(parent, DBUS_TYPE_STRUCT, nullptr, &strct);
    const char* name = filter.name.c_str();
    dbus_message_iter_append_basic(&strct, DBUS_TYPE_STRING, &name);
    dbus_message_iter_open_container(&strct, DBUS_TYPE_ARRAY, "(us)", &patterns);
    for (const auto& glob : filter.globs) {
      DBusMessageIter pattern;
      dbus_message_iter_open_container(&patterns, DBUS_TYPE_STRUCT, nullptr, &pattern);
      const dbus_uint32_t kind = 0; // 0 = glob, 1 = MIME type
      dbus_message_iter_append_basic(&pattern, DBUS_TYPE_UINT32, &kind);
      const char* g = glob.c_str();
      dbus_message_iter_append_basic(&pattern, DBUS_TYPE_STRING, &g);
      dbus_message_iter_close_container(&patterns, &pattern);
    }
    dbus_message_iter_close_container(&strct, &patterns);
    dbus_message_iter_close_container(parent, &strct);
  }

  DBusMessageIter* m_parent;
  DBusMessageIter m_dict;
};

// Glob that matches the extension in any case (globs are
// case-sensitive), e.g. "png" -> "*.[pP][nN][gG]"
std::string case_insensitive_glob(const std::string& ext)
{
  std::string glob = "*.";
  for (const char c : ext) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (std::isalpha(u)) {
      glob.push_back('[');
      glob.push_back(char(std::tolower(u)));
      glob.push_back(char(std::toupper(u)));
      glob.push_back(']');
    }
    else
      glob.push_back(c);
  }
  return glob;
}

std::string decode_file_uri(const std::string& uri)
{
  if (uri.compare(0, 7, "file://") != 0)
    return std::string();

  std::string out;
  out.reserve(uri.size());
  for (size_t i = 7; i < uri.size(); ++i) {
    char c = uri[i];
    if (c == '%' && i + 2 < uri.size()) {
      c = char((base::hex_to_int(uri[i + 1]) << 4) | base::hex_to_int(uri[i + 2]));
      i += 2;
    }
    out.push_back(c);
  }
  return out;
}

std::string random_token()
{
  std::random_device rd;
  return "laf" + std::to_string(rd() & 0x7fffffff);
}

// ---------------------------------------------------------------------
// Parent window: on Wayland the portal needs a handle exported with
// xdg-foreign to put the dialog on top of our window.

#if LAF_DLGS_WAYLAND

class ExportedWindow {
public:
  explicit ExportedWindow(wl_surface* surface)
  {
    if (!surface)
      return;

    m_display = wl_proxy_get_display(reinterpret_cast<wl_proxy*>(surface));
    if (!m_display)
      return;

    // Use our own queue so we don't dispatch the events of the
    // toolkit's objects here.
    m_queue = wl_display_create_queue(m_display);
    m_wrapper = static_cast<wl_display*>(wl_proxy_create_wrapper(m_display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(m_wrapper), m_queue);

    m_registry = wl_display_get_registry(m_wrapper);
    wl_registry_add_listener(m_registry, &s_registryListener, this);
    wl_display_roundtrip_queue(m_display, m_queue);
    if (!m_exporter)
      return;

    m_exported = zxdg_exporter_v2_export_toplevel(m_exporter, surface);
    zxdg_exported_v2_add_listener(m_exported, &s_exportedListener, this);
    wl_display_roundtrip_queue(m_display, m_queue);
  }

  ~ExportedWindow()
  {
    if (m_exported)
      zxdg_exported_v2_destroy(m_exported);
    if (m_exporter)
      zxdg_exporter_v2_destroy(m_exporter);
    if (m_registry)
      wl_registry_destroy(m_registry);
    if (m_wrapper)
      wl_proxy_wrapper_destroy(m_wrapper);
    if (m_queue)
      wl_event_queue_destroy(m_queue);
    if (m_display)
      wl_display_flush(m_display);
  }

  // Returns the parent_window string for the portal ("" if unknown)
  std::string parentWindow() const
  {
    return (m_handle.empty() ? std::string() : "wayland:" + m_handle);
  }

private:
  static const wl_registry_listener s_registryListener;
  static const zxdg_exported_v2_listener s_exportedListener;

  wl_display* m_display = nullptr;
  wl_event_queue* m_queue = nullptr;
  wl_display* m_wrapper = nullptr;
  wl_registry* m_registry = nullptr;
  zxdg_exporter_v2* m_exporter = nullptr;
  zxdg_exported_v2* m_exported = nullptr;
  std::string m_handle;
};

const wl_registry_listener ExportedWindow::s_registryListener = {
  [](void* data, wl_registry* registry, uint32_t name, const char* iface, uint32_t) {
    auto* self = static_cast<ExportedWindow*>(data);
    if (std::strcmp(iface, zxdg_exporter_v2_interface.name) == 0 && !self->m_exporter) {
      self->m_exporter =
        static_cast<zxdg_exporter_v2*>(wl_registry_bind(registry, name, &zxdg_exporter_v2_interface, 1));
    }
  },
  [](void*, wl_registry*, uint32_t) {},
};

const zxdg_exported_v2_listener ExportedWindow::s_exportedListener = {
  [](void* data, zxdg_exported_v2*, const char* handle) {
    static_cast<ExportedWindow*>(data)->m_handle = (handle ? handle : "");
  },
};

#endif // LAF_DLGS_WAYLAND

// ---------------------------------------------------------------------

// Native file dialog through the xdg-desktop-portal FileChooser
// interface. It works with any portal backend (GTK, KDE, termfilechooser,
// etc.) and inside sandboxes.
class FileDialogPortal : public FileDialog {
public:
  FileDialogPortal(const Spec&) {}

  std::string fileName() override { return m_filename; }

  void getMultipleFileNames(base::paths& output) override { output = m_filenames; }

  void setFileName(const std::string& filename) override
  {
    m_filename = filename;
    if (base::is_directory(filename)) {
      m_initialDir = filename;
      m_initialName.clear();
    }
    else {
      m_initialDir = base::get_file_path(filename);
      m_initialName = base::get_file_name(filename);
    }
  }

  Result show(void* windowNative) override
  {
    DBusError err;
    dbus_error_init(&err);

    // Private connection: we read messages from it in a loop and must
    // not steal them from other users of the shared connection.
    ConnectionPtr conn(dbus_bus_get_private(DBUS_BUS_SESSION, &err));
    if (!conn) {
      LOG(ERROR, "DLGS: Cannot connect to the session bus: %s\n", err.message);
      dbus_error_free(&err);
      return Result::Error;
    }
    dbus_connection_set_exit_on_disconnect(conn.get(), FALSE);

    std::string parent;
#if LAF_DLGS_WAYLAND
    ExportedWindow exported(static_cast<wl_surface*>(windowNative));
    parent = exported.parentWindow();
#endif

    // Subscribe to the Response signal before calling the method (the
    // request path is predictable from our unique name and a token).
    const std::string token = random_token();
    std::string sender = dbus_bus_get_unique_name(conn.get());
    if (!sender.empty() && sender[0] == ':')
      sender.erase(0, 1);
    std::replace(sender.begin(), sender.end(), '.', '_');
    std::string requestPath = std::string(kPortalPath) + "/request/" + sender + "/" + token;
    addMatch(conn.get(), requestPath);

    const bool save = (m_type == Type::SaveFile);
    MessagePtr msg(dbus_message_new_method_call(kPortalService,
                                                kPortalPath,
                                                kFileChooserIface,
                                                save ? "SaveFile" : "OpenFile"));
    {
      DBusMessageIter args;
      dbus_message_iter_init_append(msg.get(), &args);
      const char* parentStr = parent.c_str();
      const char* titleStr = m_title.c_str();
      dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &parentStr);
      dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &titleStr);

      Options options(&args);
      options.addString("handle_token", token);
      options.addBool("modal", true);
      if (m_type == Type::OpenFiles)
        options.addBool("multiple", true);
      if (m_type == Type::OpenFolder)
        options.addBool("directory", true);
      if (!m_initialDir.empty())
        options.addByteString("current_folder", m_initialDir);
      if (save && !m_initialName.empty())
        options.addString("current_name", m_initialName);

      if (m_type != Type::OpenFolder && !m_filters.empty()) {
        std::vector<Options::Filter> filters;
        Options::Filter all{ "All formats", {} };
        for (const auto& kv : m_filters)
          all.globs.push_back(case_insensitive_glob(kv.first));
        if (!save && m_filters.size() > 1)
          filters.push_back(all);

        Options::Filter current;
        for (const auto& kv : m_filters) {
          Options::Filter f{ kv.second, { case_insensitive_glob(kv.first) } };
          if (kv.first == m_defExtension)
            current = f;
          filters.push_back(f);
        }
        options.addFilters(filters);

        if (save && !current.name.empty())
          options.addCurrentFilter(current);
        else if (!save && m_filters.size() > 1)
          options.addCurrentFilter(all);
      }
      options.close();
    }

    MessagePtr reply(
      dbus_connection_send_with_reply_and_block(conn.get(), msg.get(), 5000, &err));
    if (!reply) {
      LOG(ERROR, "DLGS: FileChooser portal not available: %s\n", err.message);
      dbus_error_free(&err);
      return Result::Error;
    }

    // Old portals don't use the predictable path
    const char* handle = nullptr;
    if (dbus_message_get_args(reply.get(),
                              &err,
                              DBUS_TYPE_OBJECT_PATH,
                              &handle,
                              DBUS_TYPE_INVALID) &&
        handle && requestPath != handle) {
      requestPath = handle;
      addMatch(conn.get(), requestPath);
    }
    dbus_error_free(&err);

    return waitResponse(conn.get(), requestPath);
  }

private:
  static void addMatch(DBusConnection* conn, const std::string& path)
  {
    const std::string rule = "type='signal',interface='" + std::string(kRequestIface) +
                             "',member='Response',path='" + path + "'";
    dbus_bus_add_match(conn, rule.c_str(), nullptr);
  }

  Result waitResponse(DBusConnection* conn, const std::string& requestPath)
  {
    // TODO The UI of our window isn't updated while we wait here
    //      (the same happens with the X11 zenity/kdialog dialog).
    while (dbus_connection_read_write(conn, 100)) {
      while (DBusMessage* raw = dbus_connection_pop_message(conn)) {
        MessagePtr msg(raw);
        if (dbus_message_is_signal(msg.get(), kRequestIface, "Response") &&
            requestPath == dbus_message_get_path(msg.get())) {
          return parseResponse(msg.get());
        }
      }
    }
    LOG(ERROR, "DLGS: Lost connection with the session bus\n");
    return Result::Error;
  }

  Result parseResponse(DBusMessage* msg)
  {
    DBusMessageIter args;
    if (!dbus_message_iter_init(msg, &args) ||
        dbus_message_iter_get_arg_type(&args) != DBUS_TYPE_UINT32)
      return Result::Error;

    dbus_uint32_t response = 2;
    dbus_message_iter_get_basic(&args, &response);
    if (response == 1)
      return Result::Cancel;
    if (response != 0)
      return Result::Error;

    m_filenames.clear();
    if (dbus_message_iter_next(&args) && dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_ARRAY) {
      DBusMessageIter dict;
      dbus_message_iter_recurse(&args, &dict);
      while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter entry, variant;
        dbus_message_iter_recurse(&dict, &entry);
        const char* key = nullptr;
        dbus_message_iter_get_basic(&entry, &key);
        dbus_message_iter_next(&entry);
        dbus_message_iter_recurse(&entry, &variant);

        if (key && std::strcmp(key, "uris") == 0 &&
            dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_ARRAY) {
          DBusMessageIter uris;
          dbus_message_iter_recurse(&variant, &uris);
          while (dbus_message_iter_get_arg_type(&uris) == DBUS_TYPE_STRING) {
            const char* uri = nullptr;
            dbus_message_iter_get_basic(&uris, &uri);
            const std::string fn = decode_file_uri(uri ? uri : "");
            if (!fn.empty())
              m_filenames.push_back(fn);
            dbus_message_iter_next(&uris);
          }
        }
        dbus_message_iter_next(&dict);
      }
    }

    if (m_filenames.empty())
      return Result::Cancel;

    m_filename = m_filenames.front();
    return Result::OK;
  }

  std::string m_filename;
  base::paths m_filenames;
  std::string m_initialDir;
  std::string m_initialName;
};

} // anonymous namespace

FileDialogRef FileDialog::makePortal(const Spec& spec)
{
  return base::make_ref<FileDialogPortal>(spec);
}

} // namespace dlgs
