/*
 * Copyright (C) 2026 Kernkonzept GmbH.
 * Author(s): Jan Klötzke <jan.kloetzke@kernkonzept.com>
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#pragma once

#include <memory>

class Quota;

/**
 * An allocated quota.
 *
 * The lease keeps the quota alive. The amount goes back to the quota when the
 * lease is destroyed or reset.
 */
class Lease
{
  friend class Quota;

  Lease(std::shared_ptr<Quota> provider, unsigned amount)
  : _provider(std::move(provider)), _amount(amount)
  {}

public:
  Lease() = default;

  Lease(Lease const &) = delete;
  Lease &operator=(Lease const &) = delete;

  Lease(Lease &&o) noexcept
  : _provider(std::move(o._provider)), _amount(o._amount)
  {
    o._amount = 0;
  }

  Lease &operator=(Lease &&o) noexcept
  {
    if (this != &o)
      {
        reset();
        _provider = std::move(o._provider);
        _amount = o._amount;
        o._amount = 0;
      }
    return *this;
  }

  ~Lease()
  { reset(); }

  explicit operator bool() const
  { return _provider != nullptr; }

  unsigned used() const
  { return _amount; }

  void reset() noexcept;

private:
  std::shared_ptr<Quota> _provider;
  unsigned _amount = 0;
};

/**
 * Limits the number of instances of a resource.
 *
 * Quotas are always managed by a std::shared_ptr, see create(). Each Lease
 * taken from a quota holds a reference to it.
 */
class Quota : public std::enable_shared_from_this<Quota>
{
  friend class Lease;

  explicit Quota(unsigned limit) : _limit(limit) {}

  explicit Quota(Lease parent)
  : _limit(parent.used()), _parent(std::move(parent))
  {}

public:
  Quota(Quota const &) = delete;
  Quota &operator=(Quota const &) = delete;

  /// Create quota out of thin air
  static std::shared_ptr<Quota> create(unsigned limit)
  { return std::shared_ptr<Quota>(new Quota(limit)); }

  /**
   * Create quota, drawing `limit` instances from a parent quota.
   *
   * The new quota keeps the parent alive. The instances go back to the
   * parent when the new quota is destroyed.
   *
   * \return The new quota or nullptr if the parent has not enough instances
   *         left.
   */
  static std::shared_ptr<Quota> create(Quota &parent, unsigned limit)
  {
    Lease l = parent.take(limit);
    if (!l)
      return nullptr;

    return std::shared_ptr<Quota>(new Quota(std::move(l)));
  }

  /// The total number of instances.
  unsigned limit() const { return _limit; }

  /// The number of instances that are still available.
  unsigned left() const { return _limit - _used; }

  /**
   * Take `n` instances.
   *
   * \return The lease of the instances. The lease is empty if there are not
   *         enough instances left.
   */
  Lease take(unsigned n)
  {
    if (left() < n)
      return Lease{};

    _used += n;
    return Lease{shared_from_this(), n};
  }

  /**
   * Take `n` instances for the lifetime of the quota.
   *
   * \retval true   Success.
   * \retval false  Not enough instances left.
   */
  bool reserve_permanently(unsigned n)
  {
    if (left() < n)
      return false;

    _used += n;
    return true;
  }

private:
  /// Give back `n` instances that were taken before.
  void give_back(unsigned n) { _used -= n; }

  unsigned _limit;
  unsigned _used = 0;
  Lease _parent;
};


inline void Lease::reset() noexcept
{
  if (_provider)
    {
      _provider->give_back(_amount);
      _provider.reset();
      _amount = 0;
    }
}
