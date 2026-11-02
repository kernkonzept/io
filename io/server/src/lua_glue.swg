%module Io

%ignore std::string;

%include <typemaps.i>
%include <lua_typemap.i>
%include "std_string.i"
%include "lua_typeinfo.i"

%{

#include "virt/vdevice.h"
#include "virt/vbus_factory.h"
#include "hw/hw_device.h"
#include "hw/gpio"

int luaopen_Io(lua_State *);
int add_vbus(Vi::Device *dev);
void dump_devs(Device *d);

%}

%ignore Resource_space;
%ignore Resource_list;
%ignore Root_resource;
%ignore Vi::Dev_feature;
%ignore Hw::Dev_feature;
%ignore Mmio_data_space::_r;
%ignore Resource::map_iomem;
%ignore Resource::validate;
%ignore Resource::contains;
%ignore Resource::provider_device_handle;
%ignore Resource::provider_device_handle;
%ignore Resource::start_end;
%ignore Resource::start_size;
%ignore Resource::end;
%ignore Resource::set_empty;
%ignore Resource::lt_compare;
%ignore Resource::revoke_resource;
%ignore Mmio_data_space::alloc_ram;


%include "resource.h"

// Take over the ownership of a resource from Lua. Fail if Lua does not own
// the resource, e.g. because it was added to a device already. Otherwise two
// owners would delete it. Unlike SWIG_POINTER_RELEASE, this keeps the Lua
// handle valid.
%typemap(in, checkfn="SWIG_isptrtype") Resource *disown
%{
  if (!SWIG_IsOK(SWIG_ConvertPtr(L, $input, (void**)&$1, $descriptor,
                                 SWIG_POINTER_NO_NULL))
      || lua_islightuserdata(L, $input))
    SWIG_fail_ptr("$symname", $argnum, $descriptor);

  if (!((swig_lua_userdata *)lua_touserdata(L, $input))->own)
    {
      luaL_where(L, 1);
      lua_pushfstring(L, "Error in $symname: resource at argument number "
                         "$argnum is owned by a device already");
      lua_concat(L, 2);
      SWIG_fail;
    }

  ((swig_lua_userdata *)lua_touserdata(L, $input))->own = 0;
%}

%nodefaultctor;
%rename(Vi_dev_factory) Vi::Dev_factory;
%rename(Vi_device) Vi::Device;
%rename(Hw_dev_factory) Hw::Device_factory;
%rename(Hw_device) Hw::Device;

%nodefaultdtor Vi::Dev_factory;
%nodefaultdtor Hw::Device_factory;
%nodefaultdtor Property;

class Device
{};

class Generic_device : public Device
{
public:
  Property *property(std::string const &name);
};

%extend Generic_device
{
  void add_resource(Resource *disown)
  {
    self->add_resource(std::shared_ptr<Resource>(disown));
  }

  int nresources() const
  {
    return self->resources()->size();
  }

  Resource *resource(int idx) const
  {
    return self->resources()->at(idx).get();
  }
};

class Property
{
public:
  int set(int, std::string const &);
  int set(int, l4_uint64_t);
  int set(int, Generic_device *);
  int set(int, Resource *);
};

namespace Vi {

class Device : public Generic_device
{
public:
  void name(char const *);
  char const *name() const;
  Device *parent() const;
  Device *children() const;
  Device *next() const;
  int depth() const;
  int add_filter(cxx::String const &, cxx::String const &);
  int add_filter(cxx::String const &, unsigned long long);
  int add_filter(cxx::String const &, unsigned long long, unsigned long long);

  void dump(int) const;
};

class Dev_factory
{
public:
  virtual Device *vcreate() = 0;
  virtual Device *do_match(Hw::Device *f) = 0;

  static Device *create(std::string const &_class);
  static Device *create(Hw::Device *f);
};
}

%extend Vi::Device
{
  /**
   * Add a child device.
   *
   * On error, the device is not destroyed because Lua still references it.
   *
   * \retval 0   Success.
   * \retval <0  Error, see Vi::Device::add_child().
   */
  int add_child(Vi::Device *dev)
  {
    std::unique_ptr<Vi::Device> d(dev);
    int err = self->add_child(std::move(d));
    // On error, the device is still owned by d. Lua still references it, so
    // keep it alive.
    d.release();
    return err;
  }

  void set_name(char const *name) { self->name(name); }
};

namespace Hw {
class Device : public Generic_device
{
public:
  enum Device_flags
  {
    DF_dma_supported = 1 << 0,
    DF_multi_vbus    = 1 << 1,
  };

  Property *property(char const *name);
  void add_cid(char const *);
  void set_name(char const *);
  char const *name() const;
  bool match_cid(char const *cid) const;
  Device *parent() const;
  Device *children() const;
  Device *next() const;
  int depth() const;
  void plugin();

  void dump(int) const;
};

class Device_factory
{
public:
  virtual Device *create() = 0;
  static Device *create(char const *name);
};

}

%extend Hw::Device
{
  Hw::Device *find_by_name(std::string const &name) const
  {
    for (Hw::Device::iterator c = self->begin(0);
         c != self->end(); ++c)
      if (name == (*c)->name())
        return *c;

    return 0;
  }

  Hw::Device *__getitem(std::string const &name) const
  {
    for (Hw::Device::iterator c = self->begin(0);
         c != self->end(); ++c)
      if (name == (*c)->name())
        return *c;

    return 0;
  }

  /**
   * Add a child device.
   *
   * On error, the device is not destroyed because Lua still references it.
   *
   * \retval 0   Success.
   * \retval <0  Error, see Hw::Device::add_child().
   */
  int add_child(Hw::Device *dev)
  {
    std::unique_ptr<Hw::Device> d(dev);
    int err = self->add_child(std::move(d));
    // On error, the device is still owned by d. Lua still references it, so
    // keep it alive.
    d.release();
    return err;
  }

  void __setitem(std::string const &name, Hw::Device *dev)
  {
    dev->set_name(name);
    std::unique_ptr<Hw::Device> d(dev);
    int err = self->add_child(std::move(d));
    // See add_child() above.
    d.release();
    if (err < 0)
      return;

    if (self->parent() || self == system_bus())
      dev->plugin();
  }
};

Hw::Device *system_bus();
void dump_devs(Device *d);
int add_vbus(Vi::Device *dev);


%rename(Gpio_resource) Hw::Gpio_resource;
namespace Hw {
class Gpio_resource : public Resource
{
public:
  explicit Gpio_resource(Hw::Device *dev, unsigned start, unsigned end)
    throw(char const *);
};
}
