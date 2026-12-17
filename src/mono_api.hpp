#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

struct MonoObject;
struct MonoString;
struct MonoArray;
struct MonoClass;
struct MonoMethod;
struct MonoDomain;
struct MonoAssembly;
struct MonoImage;
struct MonoProperty;
struct MonoMethodDesc;

namespace pkp::mono {

using MonoGetRootDomainFn = MonoDomain* (*)();
using MonoDomainGetFn = MonoDomain* (*)();
using MonoThreadAttachFn = void (*)(MonoDomain*);
using MonoDomainAssemblyOpenFn = MonoAssembly* (*)(MonoDomain*, const char*);
using MonoAssemblyGetImageFn = MonoImage* (*)(MonoAssembly*);
using MonoClassFromNameFn = MonoClass* (*)(MonoImage*, const char*, const char*);
using MonoClassGetMethodFromNameFn = MonoMethod* (*)(MonoClass*, const char*, int);
using MonoClassGetPropertyFromNameFn = MonoProperty* (*)(MonoClass*, const char*);
using MonoPropertyGetGetMethodFn = MonoMethod* (*)(MonoProperty*);
using MonoCompileMethodFn = void* (*)(MonoMethod*);
using MonoRuntimeInvokeFn = MonoObject* (*)(MonoMethod*, MonoObject*, void**, MonoObject**);
using MonoObjectGetClassFn = MonoClass* (*)(MonoObject*);
using MonoStringNewFn = MonoString* (*)(MonoDomain*, const char*);
using MonoStringToUtf8Fn = char* (*)(MonoString*);
using MonoFreeFn = void (*)(void*);
using MonoArrayNewFn = MonoArray* (*)(MonoDomain*, MonoClass*, uintptr_t);
using MonoArrayAddrWithSizeFn = char* (*)(MonoArray*, int, uintptr_t);
using MonoGetByteClassFn = MonoClass* (*)();
using MonoObjectNewFn = MonoObject* (*)(MonoDomain*, MonoClass*);
using MonoGchandleNewFn = uint32_t (*)(MonoObject*, int);
using MonoGchandleFreeFn = void (*)(uint32_t);
using MonoMethodDescNewFn = MonoMethodDesc* (*)(const char*, int);
using MonoMethodDescSearchInClassFn = MonoMethod* (*)(MonoMethodDesc*, MonoClass*);
using MonoMethodDescFreeFn = void (*)(MonoMethodDesc*);

extern MonoGetRootDomainFn mono_get_root_domain;
extern MonoDomainGetFn mono_domain_get;
extern MonoThreadAttachFn mono_thread_attach;
extern MonoDomainAssemblyOpenFn mono_domain_assembly_open;
extern MonoAssemblyGetImageFn mono_assembly_get_image;
extern MonoClassFromNameFn mono_class_from_name;
extern MonoClassGetMethodFromNameFn mono_class_get_method_from_name;
extern MonoClassGetPropertyFromNameFn mono_class_get_property_from_name;
extern MonoPropertyGetGetMethodFn mono_property_get_get_method;
extern MonoCompileMethodFn mono_compile_method;
extern MonoRuntimeInvokeFn mono_runtime_invoke;
extern MonoObjectGetClassFn mono_object_get_class;
extern MonoStringNewFn mono_string_new;
extern MonoStringToUtf8Fn mono_string_to_utf8;
extern MonoFreeFn mono_free;
extern MonoArrayNewFn mono_array_new;
extern MonoArrayAddrWithSizeFn mono_array_addr_with_size;
extern MonoGetByteClassFn mono_get_byte_class;
extern MonoObjectNewFn mono_object_new;
extern MonoGchandleNewFn mono_gchandle_new;
extern MonoGchandleFreeFn mono_gchandle_free;
extern MonoMethodDescNewFn mono_method_desc_new;
extern MonoMethodDescSearchInClassFn mono_method_desc_search_in_class;
extern MonoMethodDescFreeFn mono_method_desc_free;

extern MonoDomain* root_domain;

bool resolve_symbols();
bool wait_for_root_domain(int timeout_ms);
bool initialize_runtime();
MonoImage* legacy_image();
MonoImage* mscorlib_image();
MonoClass* memory_stream_class();
void ensure_thread_attached();

MonoDomain* current_domain();
std::string string_text(MonoString* str);
std::string property_string(MonoObject* object, const char* property_name);
MonoMethod* find_method(MonoClass* klass, const char* method_desc);
void* compile_method(MonoMethod* method);
MonoString* new_string(const char* utf8);
bool create_memory_stream(const std::string& text, MonoDomain* domain,
                          MonoObject** out_stream);

} // namespace pkp::mono
