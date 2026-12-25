// Exports that describe the binding registry: version, bindingCount, structNames
// and structInfo.

#include "napi_exports.h"

#include "litestl/binding/binding_constructor.h"
#include "litestl/binding/binding_method.h"
#include "litestl/binding/binding_number.h"
#include "litestl/binding/binding_types.h"

namespace sculptcore::napi {

using binding::BindingType;

static const char *bindingTypeName(BindingType t)
{
  switch (t) {
  case BindingType::Boolean:
    return "boolean";
  case BindingType::Number:
    return "number";
  case BindingType::Pointer:
    return "pointer";
  case BindingType::Reference:
    return "reference";
  case BindingType::Struct:
    return "struct";
  case BindingType::Array:
    return "array";
  case BindingType::Method:
    return "method";
  case BindingType::Literal:
    return "literal";
  case BindingType::Constructor:
    return "constructor";
  case BindingType::Enum:
    return "enum";
  case BindingType::Union:
    return "union";
  case BindingType::ParentTemplParam:
    return "templParam";
  }
  return "unknown";
}

napi_value Version(napi_env env, napi_callback_info)
{
  napi_value v;
  napi_create_string_utf8(
      env, "sculptcore N-API addon (litestl binding runtime)", NAPI_AUTO_LENGTH, &v);
  return v;
}

napi_value BindingCount(napi_env env, napi_callback_info info)
{
  void *data;
  napi_get_cb_info(env, info, nullptr, nullptr, nullptr, &data);
  Runtime *rt = static_cast<Runtime *>(data);
  napi_value v;
  napi_create_uint32(env, static_cast<uint32_t>(rt->manager()->getBindings().size()), &v);
  return v;
}

napi_value StructNames(napi_env env, napi_callback_info info)
{
  void *data;
  napi_get_cb_info(env, info, nullptr, nullptr, nullptr, &data);
  Runtime *rt = static_cast<Runtime *>(data);

  napi_value arr;
  napi_create_array(env, &arr);
  uint32_t i = 0;
  for (const auto &pair : rt->manager()->getBindings()) {
    if (pair.value && pair.value->type == BindingType::Struct) {
      napi_value name;
      napi_create_string_utf8(env, pair.key.c_str(), NAPI_AUTO_LENGTH, &name);
      napi_set_element(env, arr, i++, name);
    }
  }
  return arr;
}

// structInfo(name) -> {size, hasDefaultCtor, members:[{name,type,offset}]}
napi_value StructInfo(napi_env env, napi_callback_info info)
{
  size_t argc = 1;
  napi_value argv[1];
  void *data;
  napi_get_cb_info(env, info, &argc, argv, nullptr, &data);
  Runtime *rt = static_cast<Runtime *>(data);

  char buf[512];
  size_t len = 0;
  if (argc >= 1)
    napi_get_value_string_utf8(env, argv[0], buf, sizeof(buf), &len);

  const binding::BindingBase *b = rt->lookup(buf);
  napi_value out;
  if (!b || b->type != BindingType::Struct) {
    napi_get_undefined(env, &out);
    return out;
  }
  const types::_StructBase *st = static_cast<const types::_StructBase *>(b);

  napi_create_object(env, &out);
  napi_value sz;
  napi_create_uint32(env, static_cast<uint32_t>(st->getSize()), &sz);
  napi_set_named_property(env, out, "size", sz);

  bool hasDefault = false;
  for (const auto *c : st->constructors) {
    if (c->params.size() == 0)
      hasDefault = true;
  }
  napi_value hd;
  napi_get_boolean(env, hasDefault, &hd);
  napi_set_named_property(env, out, "hasDefaultCtor", hd);

  napi_value members;
  napi_create_array(env, &members);
  uint32_t i = 0;
  for (const auto &m : st->members) {
    napi_value mo;
    napi_create_object(env, &mo);
    napi_value n, t, off;
    napi_create_string_utf8(env, m.name.c_str(), NAPI_AUTO_LENGTH, &n);
    napi_create_string_utf8(env, bindingTypeName(m.type->type), NAPI_AUTO_LENGTH, &t);
    napi_create_uint32(env, static_cast<uint32_t>(m.offset), &off);
    napi_set_named_property(env, mo, "name", n);
    napi_set_named_property(env, mo, "type", t);
    napi_set_named_property(env, mo, "offset", off);
    napi_set_element(env, members, i++, mo);
  }
  napi_set_named_property(env, out, "members", members);

  napi_value methods;
  napi_create_array(env, &methods);
  uint32_t mi = 0;
  for (const types::Method *m : st->methods) {
    napi_value mo;
    napi_create_object(env, &mo);
    napi_value mn, mp, mr, ms;
    napi_create_string_utf8(env, m->name.c_str(), NAPI_AUTO_LENGTH, &mn);
    napi_create_uint32(env, static_cast<uint32_t>(m->params.size()), &mp);
    napi_create_string_utf8(env,
                            m->returnType ? bindingTypeName(m->returnType->type) : "void",
                            NAPI_AUTO_LENGTH,
                            &mr);
    napi_get_boolean(env, m->isStatic, &ms);
    napi_set_named_property(env, mo, "name", mn);
    napi_set_named_property(env, mo, "params", mp);
    napi_set_named_property(env, mo, "ret", mr);
    napi_set_named_property(env, mo, "static", ms);
    napi_set_element(env, methods, mi++, mo);
  }
  napi_set_named_property(env, out, "methods", methods);
  return out;
}

} // namespace sculptcore::napi
