/*
 * Copyright (C) 2025-2026 Kernkonzept GmbH.
 * Author(s): Jean Wolter <jean.wolter@kernkonzept.com>
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#pragma once

#include <l4/re/util/meta>
#include <l4/re/util/object_registry>
#include <l4/re/util/br_manager>
#include <l4/re/util/cap_alloc>

#include <l4/sys/factory>
#include <l4/sys/cxx/ipc_epiface>
#include <l4/cxx/string>

#include <memory>
#include <vector>

#include "quota.h"
#include "server.h"
#include "virt/vbus.h"

/**
 * Factory for virtual buses and child factories.
 *
 * A new vbus is empty except for its virtual ICU. Devices are added to it at
 * runtime, see l4vbus_add_device(). A child factory is created with its own
 * quotas.
 *
 * Each vbus and each child factory takes one object of the object quota of
 * the factory. A child factory additionally takes all objects and MSIs that
 * it may hand out itself. A vbus takes its MSIs from the MSI quota. Each
 * device that is created on or copied to a vbus takes one object of the
 * quota of the factory that created the vbus.
 *
 * The factory owns all objects it created. An object is destroyed when the
 * last capability to it is gone, see destroy_orphans(), or when the factory
 * is destroyed. Its quota goes back to the factory then.
 */
class Vbus_factory : public L4::Epiface_t<Vbus_factory, L4::Factory>
{
  /// Limit stack depth for recursive destruction
  static constexpr unsigned Max_factory_depth = 16;

public:
  /**
   * Create a factory.
   *
   * \param mux         Inhibitor multiplexer
   * \param depth       Factory nesting depth
   * \param obj_quota   Quota for virtual buses, child factories and devices.
   * \param msis_quota  Quota for the MSIs of all virtual buses.
   * \param lease       The lease taken from the parent factory quota for this
   *                    factory. Empty for the root factory.
   */
  Vbus_factory(Inhibitor_mux *mux, unsigned depth,
               std::shared_ptr<Quota> obj_quota,
               std::shared_ptr<Quota> msis_quota, Lease lease = Lease{});
  virtual ~Vbus_factory();

  /**
   * Handle the create operation of the factory protocol.
   *
   * \param      rights  Rights of the factory capability. The S right is
   *                     required.
   * \param[out] res     Capability to the new object.
   * \param      type    Type of object to create:
   *                     - L4vbus::Vbus::Protocol: A vbus. The first argument
   *                       must be "new". Optional arguments are
   *                       "num_msis=<number>" for the number of MSIs of the
   *                       vbus (default: 0) and "name=<name>" for the name of
   *                       the vbus. The name is only used for debugging.
   *                     - L4::Factory::Protocol: A child factory. The
   *                       arguments are the maximum number of objects and
   *                       the maximum number of MSIs of the child factory.
   * \param      va      Arguments.
   *
   * \retval L4_EOK      Success.
   * \retval -L4_EPERM   Insufficient rights.
   * \retval -L4_EINVAL  Unknown `type` or invalid arguments.
   * \retval -L4_ENOMEM  The quota of the factory is exceeded.
   */
  long op_create(L4::Factory::Rights rights, L4::Ipc::Cap<void> &res,
                 l4_umword_t type, L4::Ipc::Varg_list_ref va);

  void destroy_orphans();

protected:
  /**
   * Create a capability to a vbus of the Lua configuration ("vbus=NAME").
   *
   * Only the root factory provides access to these virtual buses. Otherwise,
   * a client could claim the vbus of another client that has gone.
   */
  virtual long claim_static_vbus(cxx::String const &, L4::Ipc::Cap<void> &)
  { return -L4_EPERM; }

  /// Global inhibitor multiplexer
  Inhibitor_mux *_mux;

  /// MSI quota for all virtual buses of the factory.
  std::shared_ptr<Quota> _msis_quota;

private:
  long create_vbus(L4::Ipc::Cap<void> &res, L4::Ipc::Varg_list_ref va);
  long create_factory(L4::Ipc::Cap<void> &res, L4::Ipc::Varg_list_ref va);

  /// Quota for the virtual buses, child factories and devices.
  std::shared_ptr<Quota> _obj_quota;
  /// The lease in the quota of the parent factory for this factory.
  Lease _lease;
  std::vector<std::unique_ptr<Vi::System_bus>> _vbusses;
  std::vector<std::unique_ptr<Vbus_factory>> _factories;
  unsigned _depth;
};

/**
 * The root factory of io.
 *
 * The root factory additionally provides access to the virtual buses of the
 * Lua configuration. Like all factories, it requires the S right on its
 * capability, see op_create(). It may create an unlimited number of objects.
 * Its MSI quota comprises all MSIs of the system ICU. The virtual buses of
 * the Lua configuration take their MSIs from it, too.
 *
 * The `IO_factory` gets constructed when IO starts. It thereafter
 * gets registered on the IO server to serve IPC `create` calls.
 */
class IO_factory : public Vbus_factory
{
public:
  /// Initialize and register factory
  IO_factory(Inhibitor_mux *mux);

  /// Is the factory active?
  bool active()
  { return _active; }

  /**
   * Add Vbus to factory
   *
   * Add a VI::System_bus structure created by an IO config script to
   * the list of system buses managed known to the factory.
   *
   * \param vbus  Pointer to a Vi::System_bus structure
   */
  void add_vbus(Vi::System_bus *vbus);

protected:
  /**
   * Create an endpoint for a vbus of the Lua configuration if it is not
   * bound to a capability.
   *
   * \param      name  Name of the vbus.
   * \param[out] res   Result capability.
   *
   * \retval L4_EOK     Success.
   * \retval -L4_ENODEV Bus does not exist.
   * \retval -L4_EEXIST Bus is already associated with a capability.
   */
  long claim_static_vbus(cxx::String const &name,
                         L4::Ipc::Cap<void> &res) override;

private:
  /*
   * Detect vanishing Vbus clients
   */
  struct Del_cap_irq : public L4::Irqep_t<Del_cap_irq>
  {
    // Forward deletion irqs to the IO factory
    void handle_irq()
    { _io_factory->handle_irq(); }

    Del_cap_irq(IO_factory *io_factory) : _io_factory{io_factory} {}

  private:
    IO_factory *_io_factory;
  };

  // Handle vanished Vbus clients
  void handle_irq();

  // Lookup Vbus
  Vi::System_bus *lookup_vbus(cxx::String const &opt);

  Del_cap_irq _del_cap_irq;
  /// The virtual buses of the Lua configuration. They are never destroyed.
  std::vector<Vi::System_bus *> _busses;
  bool _active = false;
};
