// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_EVENT_QUEUE_INCLUDED
#define OS_WAYLAND_EVENT_QUEUE_INCLUDED
#pragma once

#include "base/concurrent_queue.h"
#include "os/event.h"
#include "os/event_queue.h"

#include <atomic>

namespace os {

class EventQueueWayland : public EventQueue {
public:
  EventQueueWayland();
  ~EventQueueWayland();

  void queueEvent(const Event& ev) override;
  void getEvent(Event& ev, double timeout) override;
  void clearEvents() override;

  bool isEmpty() const { return m_events.empty(); }

private:
  // Reads and dispatches Wayland events, waiting up to msecsTimeout
  // (-1 = forever, 0 = don't wait).
  void readEvents(int msecsTimeout);

  base::concurrent_queue<Event> m_events;
  std::atomic<bool> m_sleeping;
  int m_wakeupFd = -1;
};

using EventQueueImpl = EventQueueWayland;

} // namespace os

#endif
