/*
 * (c) 2010 Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#pragma once

#include <fnmatch.h>

#include <l4/sys/l4int.h>
#include <l4/vbus/vbus_types.h>
#include <l4/cxx/minmax>
#include <l4/cxx/string>
#include <l4/cxx/bitfield>
#include <l4/cxx/unique_ptr>

#include "resource.h"
#include "debug.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <map>
#include <memory>
#include <vector>

template<typename D> class Device_tree_mixin;

/**
 * The device tree consists of nodes with links to their parent, child and
 * sibling nodes. If there is no parent node, this node is a root node.
 * After setup, there must only be one root node.
 *
 * Each node owns its child nodes.
 * Sibling nodes have the same parent node and the same depth in the tree.
 * The siblings form a single-linked list via their next pointer.
 * The head of this single-linked list is the first child of the parent node.
 *
 * The depth describes the number of parent nodes until the root node is
 * reached.
 * The root node has depth zero.
 */
template< typename D >
class Device_tree
{
  friend class Device_tree_mixin<D>;

private:
  D *_n;        ///< next sibling node
  D *_p;        ///< parent node
  std::vector<std::unique_ptr<D>> _children; ///< child nodes, owned
  int _depth;   ///< depth of this node

public:
  Device_tree() : _n(0), _p(0), _depth(0) {}

  D *parent() const { return _p; }
  D *children() const
  { return _children.empty() ? nullptr : _children.front().get(); }
  D *next() const { return _n; }
  int depth() const { return _depth; }

private:
  /**
   * Set \a p as parent device
   *
   * \param p Parent device
   */
  void set_parent(D *p) { _p = p; }

  void add_sibling(D *s)
  { _n = s; }

  /**
   * Add \a d as child device to \a self
   *
   * \param d     Child device. On success, \a self takes ownership of it.
   * \param self  Parent device
   *
   * \retval 0           Success.
   * \retval -L4_EINVAL  The device already has a parent. It stays a child of
   *                     that parent and \a d is released because the device
   *                     is owned by that parent.
   */
  int add_child(std::unique_ptr<D> &&d, D *self)
  {
    if (d->parent())
      {
         d_printf(DBG_ERR, "warning: device %s already has a parent. Ignoring.\n",
                  d->name());
         // The device is owned by its parent already.
         d.release();
         return -L4_EINVAL;
      }

    for (iterator i = iterator(0, d.get(), L4VBUS_MAX_DEPTH); i != iterator();
         ++i)
      i->set_depth(i->depth() + depth() + 1);

    d->set_parent(self);

    if (!_children.empty())
      _children.back()->add_sibling(d.get());

    _children.push_back(std::move(d));
    return 0;
  }

  void set_depth(int d) { _depth = d; }

  /**
   * Destroy all descendants of this node.
   *
   * Descendants are destroyed deepest first, siblings in reverse order of
   * their addition. So every device is destroyed while all its ancestors are
   * still intact.
   */
  void destroy_children()
  {
    while (!_children.empty())
      {
        _children.back()->_dt.destroy_children();
        _children.pop_back();
        if (!_children.empty())
          _children.back()->add_sibling(nullptr);
      }
  }

public:
  class iterator
  {
  public:
    /**
     * Construct an iterator for a subtree of devices.
     *
     * \param p      Root node of the subtree to iterate.
     * \param c      Node to start iterating from.
     * \param depth  Maximum depth of the iterable subtree relative to `p`.
     */
    iterator(D *p, D *c, int depth = 0)
    : _p(p), _c(c), _d(depth + (p ? p->depth() : 0))
    {}

    /**
     * Construct an iterator for a subtree of devices with root node `p`.
     *
     * \param p      Root node of the subtree to iterate.
     * \param depth  Maximum depth of the iterable subtree relative to `p`.
     *
     * \pre `p` must not be nullptr.
     */
    iterator(D const *p, int depth = 0)
    : _p(p), _c(p->children()), _d(depth + p->depth())
    {}

    /// Construct an invalid iterator.
    /// At least `_c` has to be initialized corresponding to the `==` operator!
    iterator()
    : _c(0)
    {}

    bool operator == (iterator const &i) const
    {
      if (!_c && !i._c)
        return true;

      return _c == i._c && _p == i._p && _d == i._d;
    }

    bool operator != (iterator const &i) const
    { return !operator == (i); }

    D *operator -> () const { return _c; }
    D *operator * () const { return _c; }

    /// Advance to next device; if there is none, return an invalid iterator.
    iterator operator ++ ()
    {
      if (!_c)
        return *this;

      // This performs a limited-depth, depth-first search algorithm.

      if (_d > _c->depth() && _c->children())
        // go to a child if not at max depth and there are children
        _c = _c->children();
      else if (_c->next())
        // go to the next sibling
        _c = _c->next();
      else if (_c == _p)
        _c = 0;
      else
        {
          for (D *x = _c->parent(); x && x != _p; x = x->parent())
            if (x->next())
              {
                _c = x->next();
                return *this;
              }
          _c = 0;
        }

      return *this;
    }

    iterator operator ++ (int)
    {
      iterator o = *this;
      ++(*this);
      return o;
    }

  private:
    D const *_p;  ///< parent device
    D *_c;        ///< current device or end()
    int _d;       ///< max depth to iterate up to
  };
};

template< typename D >
class Device_tree_mixin
{
  friend class Device_tree<D>;

protected:
  Device_tree<D> _dt;

  /// Destroy all descendant devices, see Device_tree::destroy_children().
  void destroy_children() { _dt.destroy_children(); }

public:
  typedef typename Device_tree<D>::iterator iterator;

  iterator begin(int depth = 0) const
  { return iterator(static_cast<D const*>(this), depth); }

  static iterator end() { return iterator(); }

  D *find_by_name(char const *name) const
  {
    for (iterator c = begin(0); c != end(); ++c)
      if (strcmp((*c)->name(), name) == 0)
        return *c;

    return 0;
  }

  /**
   * Add a child device.
   *
   * \param c  Child device. On success, the device takes ownership of it and
   *           \a c is empty. On error, \a c keeps the ownership, so a caller
   *           that does not handle the error destroys the device. The only
   *           exception is a device that has a parent already: it stays owned
   *           by that parent and \a c is released.
   *
   * \retval 0    Success.
   * \retval <0   Error. See the implementations for possible errors.
   */
  virtual int add_child(std::unique_ptr<D> &&c)
  { return _dt.add_child(std::move(c), static_cast<D*>(this)); }
  virtual ~Device_tree_mixin() {}

private:
  void set_depth(int d) { return _dt.set_depth(d); }
  void set_parent(D *p) { _dt.set_parent(p); }
  void add_sibling(D *s) { _dt.add_sibling(s); }
};

class Resource_container
{
public:
  virtual Resource_list const *resources() const = 0;
  virtual bool resource_allocated(Resource const *) const  = 0;
  virtual ~Resource_container() {}
};


class Device : public Resource_container
{
public:
  /**
   * Interpretation of the opaque `source` parameter of L4::Icu::msi_info()
   * for an io vbus.
   *
   * Effectively it can be used in two modes. If is_dev_handle() is set,
   * the value is interpreted as dev_handle() and is used to lookup the device
   * on the System_bus. Otherwise it resembles a subset of the Intel VT-d
   * interrupt remapping entry structure. It's solely supported function here
   * is to lookup a PCI device by requester id (bus/device/function).
   */
  struct Msi_src_info
  {
    l4_uint64_t v = 0;
    Msi_src_info(l4_uint64_t v) : v(v) {}
    CXX_BITFIELD_MEMBER(63, 63, is_dev_handle, v);

    // is_dev_handle == 1
    CXX_BITFIELD_MEMBER( 0, 62, dev_handle, v);

    // is_dev_handle == 0
    CXX_BITFIELD_MEMBER(18, 19, query, v);

    enum Query
    {
      Query_none         = 0,
      Query_requester_id = 1,
    };

    // query == Query_requester_id
    CXX_BITFIELD_MEMBER( 8, 15, bus, v);
    CXX_BITFIELD_MEMBER( 3,  7, dev, v);
    CXX_BITFIELD_MEMBER( 0,  2, fn, v);
  };

  virtual Device *parent() const = 0;
  virtual Device *children() const = 0;
  virtual Device *next() const = 0;
  virtual int depth() const = 0;

  bool request_child_resource(std::shared_ptr<Resource> const &, Device *);
  bool alloc_child_resource(std::shared_ptr<Resource> const &, Device *);

  void request_resource(std::shared_ptr<Resource> const &r);
  void request_resources();
  void request_child_resources();
  void allocate_pending_child_resources();
  void allocate_pending_resources();

  virtual bool can_alloc_from_res(Resource const *) { return true; }

  virtual char const *name() const = 0;
  virtual char const *hid() const = 0;

  virtual void dump(int) const {};

  typedef Device_tree<Device>::iterator iterator;

  iterator begin(int depth = 0) const { return iterator(this, depth); }
  static iterator end() { return iterator(); }

  virtual int pm_suspend() = 0;
  virtual int pm_resume() = 0;

  virtual std::string get_full_path() const = 0;
};

class Property;

class Generic_device : public Device
{
private:
  typedef std::map<std::string, Property *> Property_list;
  Resource_list _resources;
  Property_list _properties;

public:
  //typedef gen_iterator<Generic_device> iterator;

  Resource_list const *resources() const override { return &_resources; }
  void add_resource(std::shared_ptr<Resource> const &r)
  { _resources.push_back(r); }

  void add_resource_rq(std::shared_ptr<Resource> const &r)
  {
    add_resource(r);
    request_resource(r);
  }

  virtual bool match_cid(cxx::String const &cid) const
  {
    if (hid() == nullptr)
      return false;

    auto cid_cstr = cxx::make_unique<char[]>(cid.len() + 1);
    __builtin_memcpy(cid_cstr.get(), cid.start(), cid.len());
    cid_cstr[cid.len()] = 0;

    if (!fnmatch(cid_cstr.get(), hid(), 0))
      return true;

    return false;
  }

  char const *name() const override { return "(noname)"; }
  char const *hid() const override { return 0; }

  int pm_suspend() override { return 0; }
  int pm_resume() override { return 0; }

  std::string get_full_path() const override;

  /**
   * Register a property
   *
   * Register a property so that it can be set via Lua. The name of the
   * property has to be unique. Hardware device drivers use the properties
   * 'hid' and 'adr' by default.
   *
   * \param name  Name of the property
   * \param prop  Property object which should be registered
   * \return 0 if the property has been registered, -EEXIST if there already
   *         is a property with the same name
   */
  int register_property(std::string const &name, Property *prop);

  /**
   * Retrieve property object
   *
   * Retrieve the property object which corresponds with \a name
   *
   * \param name  Name of the requested property
   * \return The corresponding property object if it exists, NULL otherwise
   */
  Property *property(std::string const &name);

  /**
   * Verify that the property was set and return an error otherwise.
   *
   * Verify if the property has the value of `default_value`. If so, print a
   * warning (if the ERR debug level is enabled) using the device name and
   * return an error. Otherwise just return 0 (success).
   *
   * \param prop           Property.
   * \param prop_name      Property name.
   * \param default_value  Default value to check for.
   *
   * \retval 0          Property has a non-default value.
   * \retval -L4_EINVAL Property was not set and has the default value.
   */
  template<typename P, typename V>
  int assert_property(P const &prop, std::string const &prop_name,
                      V default_value = 0)
  {
    if (prop->val() == default_value)
      {
        d_printf(DBG_ERR, "error: %s: Property '%s' not set.\n",
                 name(), prop_name.c_str());
        return -L4_EINVAL;
      }

    return 0;
  }

  /**
   * Convenience function for printing an error message with DBG_ERR verbose
   * level together with the device name.
   *
   * \param fmt  The format specifiers (sans newline) and the parameters for the
   *             error message.
   */
  void __attribute__((format(printf, 2, 3))) error(char const *fmt, ...) const
  {
    if (dlevel(DBG_ERR))
      {
        printf("ERROR: %s: ", name());
        va_list a;
        va_start(a, fmt);
        vprintf(fmt, a);
        va_end(a);
        putchar('\n');
      }
  }
};

/**
 * Base class to define device driver properties
 *
 * This class is not intended to be used directly. Instead you should inherit
 * from this class to define your own property type if necessary.
 */
class Property
{
public:
  Property() = default;
  Property &operator = (Property const &) = delete;
  Property(Property const &) = delete;

  virtual ~Property() = 0;

  /**
   * Set property value
   *
   * \param k   Array index in the case of an array property (starting from 1)
   *            and -1 in the case of a single value property.
   * \param val Property value
   */
  virtual int set(int k, std::string const &str) = 0;

  /**
   * \copydoc set(int k, std::string const &val) = 0;
   */
  virtual int set(int k, l4_int64_t val) = 0;

  /**
   * \copydoc set(int k, std::string const &val) = 0;
   */
  virtual int set(int k, Generic_device *val) = 0;

  /**
   * \copydoc set(int k, std::string const &val) = 0;
   */
  virtual int set(int k, Resource *val) = 0;
};

inline Property::~Property() {}

/// This class implements a string property
class String_property : public Property
{
private:
  std::string _s;

public:
  int set(int k, std::string const &str) override
  {
    if (k != -1)
      return -EINVAL;

    _s = str;
    return 0;
  }

  int set(int, l4_int64_t) override { return -EINVAL; }
  int set(int, Generic_device *) override { return -EINVAL; }
  int set(int, Resource *) override { return -EINVAL; }

  /// Read property value
  std::string const &val() const { return _s; }
};

/**
 * This class implements an integer property
 *
 * The value of this property is stored as a 64-bit signed integer
 */
class Int_property : public Property
{
private:
  l4_int64_t _i = 0;

public:
  Int_property() = default;
  Int_property(l4_int64_t i) : _i(i)
  {}

  operator l4_int64_t () const { return _i; }

  int set(int, std::string const &) override { return -EINVAL; }

  int set(int k, l4_int64_t i) override
  {
    if (k != -1)
      return -EINVAL;

    _i = i;
    return 0;
  }

  int set(int, Generic_device *) override { return -EINVAL; }
  int set(int, Resource *) override { return -EINVAL; }

  l4_int64_t val() const { return _i; }
};

/// This class implements a device reference property
template<typename DEVICE>
class Device_property : public Property
{
private:
  DEVICE *_dev;

public:
  Device_property(): _dev(0) {}

  int set(int, std::string const &) override { return -EINVAL; }
  int set(int, l4_int64_t) override { return -EINVAL; }
  int set(int k, Generic_device *d) override
  {
    if (k != -1)
      return -EINVAL;

    _dev = dynamic_cast<DEVICE *>(d);
    if (!_dev)
      return -EINVAL;

    return 0;
  }
  int set(int, Resource *) override { return -EINVAL; }

  DEVICE *dev() { return _dev; }
};

/// Helper function used to dump a Device instance
void dump(Device *d);
