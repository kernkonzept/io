/*
 * (c) 2011 Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */

#include "debug.h"

#include <cstdio>
#include <cstdarg>

static unsigned _debug_level = 1;
static unsigned _trace_mask;

void set_debug_level(unsigned level)
{
  _debug_level = level;
}

bool dlevel(unsigned level)
{
  return _debug_level >= level;
}

void d_printf(unsigned level, char const *fmt, ...)
{
  if (_debug_level < level)
    return;

  va_list a;
  va_start(a, fmt);
  vprintf(fmt, a);
  va_end(a);
}

/**
 * Print a message line about an object.
 *
 * The line reads "<tag>: <object>: <message>". The tag is "error" for DBG_ERR
 * and "warning" for DBG_WARN, lower levels have no tag.
 *
 * \param level   Debug level of the message.
 * \param object  Identity of the object the message is about.
 * \param fmt     Format of the message, without the trailing newline.
 * \param args    Arguments for `fmt`.
 */
void d_vprintf(unsigned level, char const *object, char const *fmt,
               va_list args)
{
  if (_debug_level < level)
    return;

  char const *tag = "";
  if (level == DBG_ERR)
    tag = "error: ";
  else if (level == DBG_WARN)
    tag = "warning: ";

  printf("%s%s: ", tag, object);
  vprintf(fmt, args);
  putchar('\n');
}

/**
 * \brief Set the mask for event tracing (See debug.h for possible trace
 * events).
 */
void set_trace_mask(unsigned mask)
{
  _trace_mask = mask;
}

/**
 * \brief Trace an event.
 *
 * \param event Event to be traced
 */
void trace_event(unsigned event, char const *fmt, ...)
{
  if ((_trace_mask & event) == 0)
    return;

  va_list a;
  va_start(a, fmt);
  vprintf(fmt, a);
  va_end(a);
}

/**
 * \brief Determine if an event was selected for tracing.
 *
 * \param event Event to be queried.
 *
 * \returns true if event was selected for tracing, false otherwise
 */
bool trace_event_enabled(unsigned event)
{
  return (_trace_mask & event);
}

// Set the ACPICA debug flags
// This function is overridden in acpi/acpi.cc.
void __attribute__((weak)) acpi_set_debug_level(unsigned) {}

