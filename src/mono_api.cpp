#include "mono_api.hpp"

#include "logging.hpp"
#include "paths.hpp"
#include "resources.hpp"

#include <cstring>
#include <ps5/kernel.h>
#include <unistd.h>

extern "C" int sceKernelLoadStartModule(const char* name, size_t argc,
                                        const void* argv, uint32_t flags,
                                        uint32_t opt, int* result);
extern "C" int sceKernelDlsym(int handle, const char* symbol, void** addrp);

namespace pkp::mono {

MonoGetRootDomainFn mono_get_root_domain = nullptr;
MonoDomainGetFn mono_domain_get = nullptr;
MonoThreadAttachFn mono_thread_attach = nullptr;
MonoDomainAssemblyOpenFn mono_domain_assembly_open = nullptr;
MonoAssemblyGetImageFn mono_assembly_get_image = nullptr;
MonoClassFromNameFn mono_class_from_name = nullptr;
MonoClassGetMethodFromNameFn mono_class_get_method_from_name = nullptr;
MonoClassGetPropertyFromNameFn mono_class_get_property_from_name = nullptr;
MonoPropertyGetGetMethodFn mono_property_get_get_method = nullptr;
MonoCompileMethodFn mono_compile_method = nullptr;
MonoRuntimeInvokeFn mono_runtime_invoke = nullptr;
MonoObjectGetClassFn mono_object_get_class = nullptr;
MonoStringNewFn mono_string_new = nullptr;
MonoStringToUtf8Fn mono_string_to_utf8 = nullptr;
MonoFreeFn mono_free = nullptr;
MonoArrayNewFn mono_array_new = nullptr;
MonoArrayAddrWithSizeFn mono_array_addr_with_size = nullptr;
MonoGetByteClassFn mono_get_byte_class = nullptr;
MonoObjectNewFn mono_object_new = nullptr;
MonoGchandleNewFn mono_gchandle_new = nullptr;
MonoGchandleFreeFn mono_gchandle_free = nullptr;
MonoMethodDescNewFn mono_method_desc_new = nullptr;
MonoMethodDescSearchInClassFn mono_method_desc_search_in_class = nullptr;
MonoMethodDescFreeFn mono_method_desc_free = nullptr;

MonoDomain* root_domain = nullptr;

namespace {

MonoImage* g_legacy_image = nullptr;
MonoImage* g_mscorlib_image = nullptr;
MonoClass* g_memory_stream_class = nullptr;
MonoMethod* g_memory_stream_ctor = nullptr;

constexpr size_t kStreamHandleCount = 16;
uint32_t g_stream_handles[kStreamHandleCount] = {};
size_t g_stream_handle_cursor = 0;

int g_mono_load_handle = -1;
uint32_t g_mono_kernel_handle = 0;

int module_handle_from_kernel(const char* module_name) {
  uint32_t handle = 0;
  if (kernel_dynlib_handle(::getpid(), module_name, &handle) != 0)
    return -1;
  return static_cast<int>(handle);
}

unsigned module_handle_from_loadstart(const char* module_path) {
  int result = 0;
  const int handle =
      sceKernelLoadStartModule(module_path, 0, nullptr, 0, 0, &result);
  return handle >= 0 ? static_cast<unsigned>(handle) : 0;
}

bool ensure_mono_module() {
  if (g_mono_load_handle > 0 || g_mono_kernel_handle != 0)
    return true;
  const char* const kMonoPaths[] = {
      "/system_ex/common_ex/lib/libmonosgen-2.0.sprx",
      "/system/common/lib/libmonosgen-2.0.sprx",
  };
  for (const char* path : kMonoPaths) {
    const unsigned handle = module_handle_from_loadstart(path);
    if (handle != 0) {
      g_mono_load_handle = static_cast<int>(handle);
      PKP_LOGI("mono: loaded module handle %u via %s", handle, path);
      break;
    }
  }
  const int kh = module_handle_from_kernel("libmonosgen-2.0.sprx");
  if (kh > 0) {
    g_mono_kernel_handle = static_cast<uint32_t>(kh);
    PKP_LOGI("mono: kernel module handle 0x%x", g_mono_kernel_handle);
  }
  return g_mono_load_handle > 0 || g_mono_kernel_handle != 0;
}

template <typename Fn>
bool resolve_one(const char* name, Fn* out, bool essential) {
  if (!ensure_mono_module()) {
    if (essential)
      PKP_LOGE("mono: libmonosgen-2.0.sprx handle not found");
    return false;
  }

  if (g_mono_kernel_handle != 0) {
    const intptr_t address =
        kernel_dynlib_dlsym(-1, g_mono_kernel_handle, name);
    if (address > 0) {
      *out = reinterpret_cast<Fn>(address);
      return true;
    }
  }
  if (g_mono_load_handle > 0) {
    void* address = nullptr;
    if (sceKernelDlsym(g_mono_load_handle, name, &address) == 0 && address) {
      *out = reinterpret_cast<Fn>(address);
      return true;
    }
  }
  if (essential)
    PKP_LOGE("mono: missing symbol %s", name);
  return false;
}

MonoAssembly* open_assembly_paths(const char* path, const char* fallback) {
  if (!mono_domain_assembly_open || !root_domain)
    return nullptr;
  MonoAssembly* assembly = mono_domain_assembly_open(root_domain, path);
  if (!assembly && fallback)
    assembly = mono_domain_assembly_open(root_domain, fallback);
  if (!assembly)
    PKP_LOGE("mono: failed to open assembly %s (fallback %s)", path,
             fallback ? fallback : "-");
  return assembly;
}

bool ensure_memory_stream() {
  if (g_memory_stream_class && g_memory_stream_ctor)
    return true;
  if (!g_mscorlib_image)
    return false;
  g_memory_stream_class =
      mono_class_from_name(g_mscorlib_image, "System.IO", "MemoryStream");
  if (!g_memory_stream_class) {
    PKP_LOGE("mono: System.IO.MemoryStream class not found");
    return false;
  }
  g_memory_stream_ctor = find_method(g_memory_stream_class, ":.ctor(byte[])");
  if (!g_memory_stream_ctor) {
    PKP_LOGE("mono: MemoryStream(byte[]) ctor not found");
    return false;
  }
  return true;
}

} // namespace

bool resolve_symbols() {
  bool ok = true;
  ok &= resolve_one("mono_get_root_domain", &mono_get_root_domain, true);
  ok &= resolve_one("mono_domain_get", &mono_domain_get, false);
  ok &= resolve_one("mono_thread_attach", &mono_thread_attach, true);
  ok &= resolve_one("mono_domain_assembly_open", &mono_domain_assembly_open, true);
  ok &= resolve_one("mono_assembly_get_image", &mono_assembly_get_image, true);
  ok &= resolve_one("mono_class_from_name", &mono_class_from_name, true);
  ok &= resolve_one("mono_class_get_method_from_name", &mono_class_get_method_from_name, true);
  ok &= resolve_one("mono_class_get_property_from_name", &mono_class_get_property_from_name, true);
  ok &= resolve_one("mono_property_get_get_method", &mono_property_get_get_method, true);
  ok &= resolve_one("mono_compile_method", &mono_compile_method, true);
  ok &= resolve_one("mono_runtime_invoke", &mono_runtime_invoke, true);
  ok &= resolve_one("mono_object_get_class", &mono_object_get_class, true);
  ok &= resolve_one("mono_string_new", &mono_string_new, true);
  ok &= resolve_one("mono_string_to_utf8", &mono_string_to_utf8, true);
  ok &= resolve_one("mono_free", &mono_free, true);
  ok &= resolve_one("mono_array_new", &mono_array_new, true);
  ok &= resolve_one("mono_array_addr_with_size", &mono_array_addr_with_size, true);
  ok &= resolve_one("mono_get_byte_class", &mono_get_byte_class, true);
  ok &= resolve_one("mono_object_new", &mono_object_new, true);
  ok &= resolve_one("mono_gchandle_new", &mono_gchandle_new, true);
  ok &= resolve_one("mono_gchandle_free", &mono_gchandle_free, false);
  ok &= resolve_one("mono_method_desc_new", &mono_method_desc_new, true);
  ok &= resolve_one("mono_method_desc_search_in_class", &mono_method_desc_search_in_class, true);
  ok &= resolve_one("mono_method_desc_free", &mono_method_desc_free, true);
  if (!ok)
    return false;
  PKP_LOGI("mono: symbols resolved (get_root_domain=%p domain_get=%p)",
           reinterpret_cast<void*>(mono_get_root_domain),
           reinterpret_cast<void*>(mono_domain_get));
  return true;
}

bool wait_for_root_domain(int timeout_ms) {
  const int steps = timeout_ms > 0 ? timeout_ms / 100 : 1;
  MonoDomain* domain = nullptr;
  for (int i = 0; i < steps; ++i) {
    domain = mono_get_root_domain ? mono_get_root_domain() : nullptr;
    if (!domain && mono_domain_get)
      domain = mono_domain_get();
    if (domain) {
      root_domain = domain;
      PKP_LOGI("mono: root domain ready %p after %d ms",
               static_cast<void*>(root_domain), i * 100);
      return true;
    }
    if (i > 0 && (i % 50) == 0)
      PKP_LOGI("mono: waiting for root domain (%d ms)...", i * 100);
    ::usleep(100 * 1000);
  }
  PKP_LOGE("mono: root domain still null after %d ms", timeout_ms);
  return false;
}

bool initialize_runtime() {
  if (!root_domain)
    root_domain = mono_get_root_domain ? mono_get_root_domain() : nullptr;
  if (!root_domain && mono_domain_get)
    root_domain = mono_domain_get();
  if (!root_domain) {
    PKP_LOGE("mono: root domain unavailable");
    return false;
  }
  if (mono_thread_attach)
    mono_thread_attach(root_domain);

  MonoAssembly* legacy =
      open_assembly_paths(kLegacyAssemblyPath,
                          "/system_ex/common_ex/lib/Sce.Vsh.ShellUI.Legacy.dll.sprx");
  if (!legacy)
    return false;
  g_legacy_image = mono_assembly_get_image(legacy);
  if (!g_legacy_image) {
    PKP_LOGE("mono: legacy image unavailable");
    return false;
  }

  MonoAssembly* mscorlib =
      open_assembly_paths(kMscorlibAssemblyPath,
                          "/system_ex/common_ex/lib/mscorlib.dll.sprx");
  if (!mscorlib)
    return false;
  g_mscorlib_image = mono_assembly_get_image(mscorlib);
  if (!g_mscorlib_image) {
    PKP_LOGE("mono: mscorlib image unavailable");
    return false;
  }

  PKP_LOGI("mono: root=%p legacy=%p mscorlib=%p", static_cast<void*>(root_domain),
           static_cast<void*>(g_legacy_image),
           static_cast<void*>(g_mscorlib_image));
  return true;
}

MonoImage* legacy_image() { return g_legacy_image; }
MonoImage* mscorlib_image() { return g_mscorlib_image; }

MonoClass* memory_stream_class() {
  ensure_memory_stream();
  return g_memory_stream_class;
}

void ensure_thread_attached() {
  if (root_domain && mono_thread_attach &&
      (!mono_domain_get || mono_domain_get() == nullptr))
    mono_thread_attach(root_domain);
}

MonoDomain* current_domain() {
  MonoDomain* domain =
      (mono_domain_get ? mono_domain_get() : nullptr);
  return domain ? domain : root_domain;
}

std::string string_text(MonoString* str) {
  if (!str || !mono_string_to_utf8)
    return {};
  char* utf8 = mono_string_to_utf8(str);
  if (!utf8)
    return {};
  std::string result(utf8);
  if (mono_free)
    mono_free(utf8);
  return result;
}

std::string property_string(MonoObject* object, const char* property_name) {
  if (!object || !property_name || !mono_object_get_class ||
      !mono_class_get_property_from_name || !mono_property_get_get_method ||
      !mono_runtime_invoke)
    return {};
  MonoClass* klass = mono_object_get_class(object);
  if (!klass)
    return {};
  MonoProperty* property =
      mono_class_get_property_from_name(klass, property_name);
  if (!property)
    return {};
  MonoMethod* getter = mono_property_get_get_method(property);
  if (!getter)
    return {};
  MonoObject* exception = nullptr;
  MonoObject* result =
      mono_runtime_invoke(getter, object, nullptr, &exception);
  if (exception || !result)
    return {};
  return string_text(reinterpret_cast<MonoString*>(result));
}

MonoMethod* find_method(MonoClass* klass, const char* method_desc) {
  if (!klass || !method_desc || !mono_method_desc_new ||
      !mono_method_desc_search_in_class || !mono_method_desc_free)
    return nullptr;
  MonoMethodDesc* desc = mono_method_desc_new(method_desc, 1);
  if (!desc)
    return nullptr;
  MonoMethod* method = mono_method_desc_search_in_class(desc, klass);
  mono_method_desc_free(desc);
  return method;
}

void* compile_method(MonoMethod* method) {
  if (!method || !mono_compile_method)
    return nullptr;
  return mono_compile_method(method);
}

MonoString* new_string(const char* utf8) {
  MonoDomain* domain = current_domain();
  if (!domain || !utf8 || !mono_string_new)
    return nullptr;
  return mono_string_new(domain, utf8);
}

bool create_memory_stream(const std::string& text, MonoDomain* domain,
                          MonoObject** out_stream) {
  if (!out_stream)
    return false;
  *out_stream = nullptr;
  if (!domain)
    domain = current_domain();
  if (!domain || text.empty() || !ensure_memory_stream())
    return false;

  MonoArray* array = mono_array_new(
      domain, mono_get_byte_class(), static_cast<uintptr_t>(text.size()));
  if (!array)
    return false;
  char* array_data = mono_array_addr_with_size(array, 1, 0);
  if (!array_data)
    return false;
  std::memcpy(array_data, text.data(), text.size());

  MonoObject* stream = mono_object_new(domain, g_memory_stream_class);
  if (!stream)
    return false;
  void* args[] = {array};
  MonoObject* exception = nullptr;
  mono_runtime_invoke(g_memory_stream_ctor, stream, args, &exception);
  if (exception) {
    PKP_LOGE("mono: MemoryStream ctor threw");
    return false;
  }

  if (mono_gchandle_new) {
    const uint32_t old = g_stream_handles[g_stream_handle_cursor];
    if (old != 0 && mono_gchandle_free)
      mono_gchandle_free(old);
    const uint32_t handle = mono_gchandle_new(stream, 1);
    g_stream_handles[g_stream_handle_cursor] = handle;
    g_stream_handle_cursor =
        (g_stream_handle_cursor + 1) % kStreamHandleCount;
  }
  *out_stream = stream;
  return true;
}

} // namespace pkp::mono
