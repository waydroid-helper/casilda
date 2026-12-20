/*
 * Forward pointer protocols between the nested seat and GTK's Wayland surface.
 *
 * SPDX-License-Identifier: LGPL-2.1-only
 */

#define WLR_USE_UNSTABLE 1
#define G_LOG_DOMAIN "Casilda"

#include "casilda-private.h"

#ifdef GDK_WINDOWING_WAYLAND

#include <math.h>
#include <gdk/wayland/gdkwayland.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/util/region.h>

#include "pointer-constraints-unstable-v1-client-protocol.h"
#include "relative-pointer-unstable-v1-client-protocol.h"

struct _CasildaPointerBridge
{
  GtkWidget *widget;
  struct wlr_seat *seat;
  struct wlr_relative_pointer_manager_v1 *relative;
  struct wlr_pointer_constraints_v1 *constraints;
  struct wl_listener new_relative;
  struct wl_listener relative_destroy;
  struct wl_listener new_constraint;
  struct wl_listener pointer_focus;
  struct wl_listener keyboard_focus;

  /* The constraint belongs to wlroots. Only watch the pointer-focused
   * surface, including while its activation region is out of reach. */
  struct wlr_pointer_constraint_v1 *constraint;
  struct wl_listener destroy;
  struct wl_listener set_region;
  struct wl_listener unmap;
  double surface_x, surface_y, ratio;
  gboolean active;

  /* The outer display, seat and pointer belong to GDK. */
  struct wl_registry *registry;
  uint32_t relative_name, constraint_name;
  struct zwp_relative_pointer_manager_v1 *relative_manager;
  struct zwp_pointer_constraints_v1 *constraint_manager;
  struct zwp_relative_pointer_v1 *relative_pointer;
  struct zwp_locked_pointer_v1 *lock;
  struct zwp_confined_pointer_v1 *confine;
  GdkSurface *host_surface;
  graphene_rect_t bounds;
  gulong layout_handler;
};

static struct wl_pointer *
get_host_pointer (CasildaPointerBridge *bridge)
{
  GdkDisplay *display = gtk_widget_get_display (bridge->widget);
  GdkSeat *seat = gdk_display_get_default_seat (display);
  GdkDevice *pointer = seat ? gdk_seat_get_pointer (seat) : NULL;

  return pointer ? gdk_wayland_device_get_wl_pointer (pointer) : NULL;
}

static void
relative_motion (void *data, struct zwp_relative_pointer_v1 *pointer,
                 uint32_t hi, uint32_t lo, wl_fixed_t dx, wl_fixed_t dy,
                 wl_fixed_t dx_unaccel, wl_fixed_t dy_unaccel)
{
  CasildaPointerBridge *bridge = data;
  GtkNative *native = gtk_widget_get_native (bridge->widget);
  graphene_rect_t bounds;

  if (pointer != bridge->relative_pointer || !bridge->seat->pointer_state.focused_surface ||
      !native || !gtk_widget_compute_bounds (bridge->widget, GTK_WIDGET (native), &bounds) ||
      bounds.size.width <= 0 || bounds.size.height <= 0)
    return;

  /* Accelerated motion uses the same logical units as wl_pointer.motion.
   * Preserve the original unaccelerated values for applications using raw input. */
  wlr_relative_pointer_manager_v1_send_relative_motion (
    bridge->relative, bridge->seat, ((uint64_t) hi << 32) | lo,
    wl_fixed_to_double (dx) * bridge->ratio * gtk_widget_get_width (bridge->widget) / bounds.size.width,
    wl_fixed_to_double (dy) * bridge->ratio * gtk_widget_get_height (bridge->widget) / bounds.size.height,
    wl_fixed_to_double (dx_unaccel), wl_fixed_to_double (dy_unaccel));
}

static const struct zwp_relative_pointer_v1_listener relative_listener = {
  .relative_motion = relative_motion,
};

static gboolean
can_receive_pointer (CasildaPointerBridge *bridge)
{
  return bridge->seat->pointer_state.focused_surface &&
         gtk_widget_get_mapped (bridge->widget) && gtk_widget_get_can_target (bridge->widget) &&
         gtk_widget_is_sensitive (bridge->widget);
}

/* A single subscription to the host is sufficient. wlroots distributes
 * motion to all the focused client's relative pointers. Watch one of
 * those pointers so we can unsubscribe when the last one is destroyed. */
static void
update_relative_pointer (CasildaPointerBridge *bridge, struct wlr_relative_pointer_v1 *destroying)
{
  if (!bridge->relative_manager || !bridge->relative)
    return;

  wl_list_remove (&bridge->relative_destroy.link);
  wl_list_init (&bridge->relative_destroy.link);
  struct wlr_relative_pointer_v1 *receiver = NULL;
  if (can_receive_pointer (bridge))
    {
      struct wlr_relative_pointer_v1 *candidate;
      wl_list_for_each (candidate, &bridge->relative->relative_pointers, link)
        {
          if (candidate != destroying && candidate->seat == bridge->seat &&
              wlr_seat_client_from_pointer_resource (candidate->pointer_resource) ==
              bridge->seat->pointer_state.focused_client)
            {
              receiver = candidate;
              break;
            }
        }
    }

  if (!receiver)
    {
      g_clear_pointer (&bridge->relative_pointer, zwp_relative_pointer_v1_destroy);
      return;
    }

  wl_signal_add (&receiver->events.destroy, &bridge->relative_destroy);
  if (!bridge->relative_pointer)
    {
      struct wl_pointer *pointer = get_host_pointer (bridge);
      if (!pointer)
        return;

      bridge->relative_pointer =
        zwp_relative_pointer_manager_v1_get_relative_pointer (bridge->relative_manager, pointer);
      zwp_relative_pointer_v1_add_listener (bridge->relative_pointer, &relative_listener, bridge);
    }
}

static void
on_new_relative (struct wl_listener *listener, G_GNUC_UNUSED void *data)
{
  CasildaPointerBridge *bridge = wl_container_of (listener, bridge, new_relative);

  update_relative_pointer (bridge, NULL);
}

static void
on_relative_destroy (struct wl_listener *listener, void *data)
{
  CasildaPointerBridge *bridge = wl_container_of (listener, bridge, relative_destroy);

  /* The dying resource is still in the manager's list during this callback. */
  update_relative_pointer (bridge, data);
}

static void
set_active (CasildaPointerBridge *bridge, gboolean active)
{
  if (bridge->active == active)
    return;

  bridge->active = active;
  if (active)
    wlr_pointer_constraint_v1_send_activated (bridge->constraint);
  else
    /* This may synchronously destroy a one-shot constraint. */
    wlr_pointer_constraint_v1_send_deactivated (bridge->constraint);
}

static void
host_locked (void *data, G_GNUC_UNUSED struct zwp_locked_pointer_v1 *lock)
{
  set_active (data, TRUE);
}

static void
host_unlocked (void *data, G_GNUC_UNUSED struct zwp_locked_pointer_v1 *lock)
{
  set_active (data, FALSE);
}

static const struct zwp_locked_pointer_v1_listener lock_listener = {
  .locked = host_locked,
  .unlocked = host_unlocked,
};

static void
host_confined (void *data, G_GNUC_UNUSED struct zwp_confined_pointer_v1 *confine)
{
  set_active (data, TRUE);
}

static void
host_unconfined (void *data, G_GNUC_UNUSED struct zwp_confined_pointer_v1 *confine)
{
  set_active (data, FALSE);
}

static const struct zwp_confined_pointer_v1_listener confine_listener = {
  .confined = host_confined,
  .unconfined = host_unconfined,
};

static void
release_host_constraint (CasildaPointerBridge *bridge)
{
  g_clear_pointer (&bridge->lock, zwp_locked_pointer_v1_destroy);
  g_clear_pointer (&bridge->confine, zwp_confined_pointer_v1_destroy);
  if (bridge->host_surface)
    {
      g_clear_signal_handler (&bridge->layout_handler, gdk_surface_get_frame_clock (bridge->host_surface));
      g_object_set_data (G_OBJECT (bridge->host_surface), "casilda-pointer-owner", NULL);
      g_clear_object (&bridge->host_surface);
    }
  set_active (bridge, FALSE);
}

static void
forget_constraint (CasildaPointerBridge *bridge)
{
  if (!bridge->constraint)
    return;

  wl_list_remove (&bridge->destroy.link);
  wl_list_remove (&bridge->set_region.link);
  wl_list_remove (&bridge->unmap.link);
  release_host_constraint (bridge);
  bridge->constraint = NULL;
}

static void
on_constraint_destroy (struct wl_listener *listener, G_GNUC_UNUSED void *data)
{
  CasildaPointerBridge *bridge = wl_container_of (listener, bridge, destroy);

  /* The client has already destroyed the object. Do not send an unlock. */
  bridge->active = FALSE;
  forget_constraint (bridge);
}

static void
on_constraint_unmap (struct wl_listener *listener, G_GNUC_UNUSED void *data)
{
  CasildaPointerBridge *bridge = wl_container_of (listener, bridge, unmap);

  forget_constraint (bridge);
}

/* Convert the guest surface's input region to the outer wl_surface. A GTK
 * native can include decorations, toolbars and several compositor widgets. */
static struct wl_region *
host_region (CasildaPointerBridge *bridge, GtkNative *native, pixman_region32_t *region)
{
  GtkWidget *widget = bridge->widget;
  GdkDisplay *display = gtk_widget_get_display (widget);
  graphene_rect_t bounds;
  double tx, ty;
  int width = gtk_widget_get_width (widget);
  int height = gtk_widget_get_height (widget);
  int count;

  if (width <= 0 || height <= 0 ||
      !gtk_widget_compute_bounds (widget, GTK_WIDGET (native), &bounds) ||
      bounds.size.width <= 0 || bounds.size.height <= 0)
    return NULL;

  gtk_native_get_surface_transform (native, &tx, &ty);
  bridge->bounds = bounds;
  double scale_x = bounds.size.width / (double) width;
  double scale_y = bounds.size.height / (double) height;
  double left = bounds.origin.x - tx;
  double top = bounds.origin.y - ty;
  struct wl_region *result = NULL;
  pixman_box32_t *boxes = pixman_region32_rectangles (region, &count);

  for (int i = 0; i < count; i++)
    {
      double x1 = MAX (0, bridge->surface_x + boxes[i].x1 / bridge->ratio);
      double y1 = MAX (0, bridge->surface_y + boxes[i].y1 / bridge->ratio);
      double x2 = MIN (width, bridge->surface_x + boxes[i].x2 / bridge->ratio);
      double y2 = MIN (height, bridge->surface_y + boxes[i].y2 / bridge->ratio);
      if (x2 <= x1 || y2 <= y1)
        continue;

      if (!result)
        result = wl_compositor_create_region (gdk_wayland_display_get_wl_compositor (display));

      int x = floor (left + x1 * scale_x);
      int y = floor (top + y1 * scale_y);
      wl_region_add (result, x, y, ceil (left + x2 * scale_x) - x, ceil (top + y2 * scale_y) - y);
    }

  return result;
}

static pixman_region32_t *
constraint_region (struct wlr_pointer_constraint_v1 *constraint)
{
  /* wlroots leaves region empty on creation with a null region until
   * the next commit. A client may lock an already mapped surface. */
  return pixman_region32_not_empty (&constraint->current.region)
         ? &constraint->region : &constraint->surface->input_region;
}

static void on_host_layout (GdkFrameClock *clock, CasildaPointerBridge *bridge);

static void
update_constraint (CasildaPointerBridge *bridge)
{
  struct wlr_pointer_constraint_v1 *constraint = bridge->constraint;
  if (!constraint || !bridge->constraint_manager)
    return;

  GtkNative *native = gtk_widget_get_native (bridge->widget);
  GdkSurface *surface = native ? gtk_native_get_surface (native) : NULL;
  struct wlr_seat_pointer_state *pointer = &bridge->seat->pointer_state;
  struct wl_pointer *host_pointer = get_host_pointer (bridge);
  struct wlr_surface *keyboard = bridge->seat->keyboard_state.focused_surface;

  pixman_region32_t *region = constraint_region (constraint);

  if (!surface || !host_pointer || !can_receive_pointer (bridge) || !gtk_widget_has_focus (bridge->widget) ||
      pointer->focused_surface != constraint->surface || !constraint->surface->mapped ||
      !keyboard || wlr_surface_get_root_surface (constraint->surface) != wlr_surface_get_root_surface (keyboard) ||
      !pixman_region32_contains_point (region, floor (pointer->sx), floor (pointer->sy), NULL))
    {
      release_host_constraint (bridge);
      return;
    }

  /* The protocol forbids even two pending requests for the same seat
   * and native surface, including requests from sibling widgets. */
  if (!bridge->host_surface && g_object_get_data (G_OBJECT (surface), "casilda-pointer-owner"))
    return;

  struct wl_region *area = host_region (bridge, native, region);
  if (!area)
    {
      release_host_constraint (bridge);
      return;
    }

  if (bridge->host_surface)
    {
      if (bridge->lock)
        zwp_locked_pointer_v1_set_region (bridge->lock, area);
      else
        zwp_confined_pointer_v1_set_region (bridge->confine, area);
      gdk_wayland_surface_force_next_commit (surface);
      gtk_widget_queue_draw (bridge->widget);
    }
  else
    {
      struct wl_surface *wl_surface = gdk_wayland_surface_get_wl_surface (surface);
      bridge->host_surface = g_object_ref (surface);
      g_object_set_data (G_OBJECT (surface), "casilda-pointer-owner", bridge);
      bridge->layout_handler =
        g_signal_connect_after (gdk_surface_get_frame_clock (surface), "layout", G_CALLBACK (on_host_layout), bridge);
      if (constraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED)
        {
          bridge->lock = zwp_pointer_constraints_v1_lock_pointer (
            bridge->constraint_manager, wl_surface, host_pointer, area, constraint->lifetime);
          zwp_locked_pointer_v1_add_listener (bridge->lock, &lock_listener, bridge);
        }
      else
        {
          bridge->confine = zwp_pointer_constraints_v1_confine_pointer (
            bridge->constraint_manager, wl_surface, host_pointer, area, constraint->lifetime);
          zwp_confined_pointer_v1_add_listener (bridge->confine, &confine_listener, bridge);
        }
    }

  wl_region_destroy (area);
}

/* GTK can change an ancestor's transform without allocating the guest
 * again. Follow the displayed bounds while the host has a constraint. */
static void
on_host_layout (G_GNUC_UNUSED GdkFrameClock *clock, CasildaPointerBridge *bridge)
{
  GtkNative *native = gtk_widget_get_native (bridge->widget);
  graphene_rect_t bounds;

  if (!native || !gtk_widget_compute_bounds (bridge->widget, GTK_WIDGET (native), &bounds) ||
      !graphene_rect_equal (&bounds, &bridge->bounds))
    update_constraint (bridge);
}

static void
on_set_region (struct wl_listener *listener, G_GNUC_UNUSED void *data)
{
  CasildaPointerBridge *bridge = wl_container_of (listener, bridge, set_region);

  update_constraint (bridge);
}

static void
watch_constraint (CasildaPointerBridge *bridge, struct wlr_pointer_constraint_v1 *constraint)
{
  if (constraint == bridge->constraint)
    return;

  forget_constraint (bridge);
  if (!constraint)
    return;

  bridge->constraint = constraint;
  bridge->destroy.notify = on_constraint_destroy;
  wl_signal_add (&constraint->events.destroy, &bridge->destroy);
  bridge->set_region.notify = on_set_region;
  wl_signal_add (&constraint->events.set_region, &bridge->set_region);
  bridge->unmap.notify = on_constraint_unmap;
  wl_signal_add (&constraint->surface->events.unmap, &bridge->unmap);
  update_constraint (bridge);
}

static void
on_new_constraint (struct wl_listener *listener, void *data)
{
  CasildaPointerBridge *bridge = wl_container_of (listener, bridge, new_constraint);
  struct wlr_pointer_constraint_v1 *constraint = data;

  if (constraint->seat == bridge->seat &&
      constraint->surface == bridge->seat->pointer_state.focused_surface)
    watch_constraint (bridge, constraint);
}

static void
on_pointer_focus (struct wl_listener *listener, G_GNUC_UNUSED void *data)
{
  CasildaPointerBridge *bridge = wl_container_of (listener, bridge, pointer_focus);

  forget_constraint (bridge);
  update_relative_pointer (bridge, NULL);
}

static void
on_keyboard_focus (struct wl_listener *listener, G_GNUC_UNUSED void *data)
{
  CasildaPointerBridge *bridge = wl_container_of (listener, bridge, keyboard_focus);

  update_constraint (bridge);
}

static void
registry_global (void *data, struct wl_registry *registry, uint32_t name,
                 const char *interface, G_GNUC_UNUSED uint32_t version)
{
  CasildaPointerBridge *bridge = data;

  if (bridge->relative && !bridge->relative_manager &&
      g_str_equal (interface, zwp_relative_pointer_manager_v1_interface.name))
    {
      bridge->relative_name = name;
      bridge->relative_manager = wl_registry_bind (registry, name, &zwp_relative_pointer_manager_v1_interface, 1);
      update_relative_pointer (bridge, NULL);
    }
  else if (bridge->constraints && !bridge->constraint_manager &&
           g_str_equal (interface, zwp_pointer_constraints_v1_interface.name))
    {
      bridge->constraint_name = name;
      bridge->constraint_manager = wl_registry_bind (registry, name, &zwp_pointer_constraints_v1_interface, 1);
      update_constraint (bridge);
    }
}

static void
registry_global_remove (void *data, G_GNUC_UNUSED struct wl_registry *registry, uint32_t name)
{
  CasildaPointerBridge *bridge = data;

  if (bridge->relative_manager && name == bridge->relative_name)
    {
      wl_list_remove (&bridge->relative_destroy.link);
      wl_list_init (&bridge->relative_destroy.link);
      g_clear_pointer (&bridge->relative_pointer, zwp_relative_pointer_v1_destroy);
      g_clear_pointer (&bridge->relative_manager, zwp_relative_pointer_manager_v1_destroy);
    }
  else if (bridge->constraint_manager && name == bridge->constraint_name)
    {
      release_host_constraint (bridge);
      g_clear_pointer (&bridge->constraint_manager, zwp_pointer_constraints_v1_destroy);
    }
}

static const struct wl_registry_listener registry_listener = {
  .global = registry_global,
  .global_remove = registry_global_remove,
};

CasildaPointerBridge *
casilda_pointer_bridge_new (GtkWidget *widget, struct wl_display *display, struct wlr_seat *seat)
{
  GdkDisplay *host = gtk_widget_get_display (widget);
  if (!GDK_IS_WAYLAND_DISPLAY (host))
    return NULL;

  CasildaPointerBridge *bridge = g_new0 (CasildaPointerBridge, 1);
  bridge->widget = widget;
  bridge->ratio = 1.0;
  bridge->seat = seat;
  bridge->relative_destroy.notify = on_relative_destroy;
  wl_list_init (&bridge->relative_destroy.link);

  /* Publish the supported globals before the first child connects, but
   * let GDK dispatch the host registry without a reentrant round trip. */
  if (gdk_wayland_display_query_registry (host, zwp_relative_pointer_manager_v1_interface.name))
    bridge->relative = wlr_relative_pointer_manager_v1_create (display);
  if (gdk_wayland_display_query_registry (host, zwp_pointer_constraints_v1_interface.name))
    bridge->constraints = wlr_pointer_constraints_v1_create (display);

  if (!bridge->constraints && !bridge->relative)
    {
      g_free (bridge);
      return NULL;
    }
  if (bridge->relative)
    {
      bridge->new_relative.notify = on_new_relative;
      wl_signal_add (&bridge->relative->events.new_relative_pointer, &bridge->new_relative);
    }
  if (bridge->constraints)
    {
      bridge->new_constraint.notify = on_new_constraint;
      wl_signal_add (&bridge->constraints->events.new_constraint, &bridge->new_constraint);
    }

  bridge->registry = wl_display_get_registry (gdk_wayland_display_get_wl_display (host));
  wl_registry_add_listener (bridge->registry, &registry_listener, bridge);

  bridge->pointer_focus.notify = on_pointer_focus;
  wl_signal_add (&seat->pointer_state.events.focus_change, &bridge->pointer_focus);
  bridge->keyboard_focus.notify = on_keyboard_focus;
  wl_signal_add (&seat->keyboard_state.events.focus_change, &bridge->keyboard_focus);

  return bridge;
}

void
casilda_pointer_bridge_motion (CasildaPointerBridge *bridge, double x, double y, double ratio)
{
  if (!bridge)
    return;

  bridge->ratio = ratio;
  if (!bridge->constraints)
    return;

  struct wlr_seat_pointer_state *pointer = &bridge->seat->pointer_state;
  if (!pointer->focused_surface)
    return;

  /* Use the hit-tested coordinates, including scrolling and subsurfaces. */
  bridge->surface_x = x - pointer->sx / ratio;
  bridge->surface_y = y - pointer->sy / ratio;

  if (!bridge->constraint)
    watch_constraint (bridge, wlr_pointer_constraints_v1_constraint_for_surface (
      bridge->constraints, pointer->focused_surface, bridge->seat));
  else if (!bridge->host_surface)
    update_constraint (bridge);
}

void
casilda_pointer_bridge_refresh (CasildaPointerBridge *bridge)
{
  if (!bridge)
    return;
  update_relative_pointer (bridge, NULL);
  update_constraint (bridge);
}

gboolean
casilda_pointer_bridge_filter_motion (CasildaPointerBridge *bridge, double *x, double *y)
{
  if (!bridge || !bridge->active)
    return FALSE;

  /* A locked pointer receives buttons and axes, but never absolute motion.
   * For confinement, apply the exact guest region as well. The host region
   * is rounded out to integer coordinates after the GTK transform. */
  if (bridge->lock)
    return TRUE;

  struct wlr_seat_pointer_state *pointer = &bridge->seat->pointer_state;
  double sx, sy;
  if (!wlr_region_confine (constraint_region (bridge->constraint), pointer->sx, pointer->sy,
                           (*x - bridge->surface_x) * bridge->ratio,
                           (*y - bridge->surface_y) * bridge->ratio, &sx, &sy))
    return TRUE;

  *x = bridge->surface_x + sx / bridge->ratio;
  *y = bridge->surface_y + sy / bridge->ratio;
  return FALSE;
}

void
casilda_pointer_bridge_free (CasildaPointerBridge *bridge)
{
  forget_constraint (bridge);
  wl_list_remove (&bridge->relative_destroy.link);
  wl_list_remove (&bridge->pointer_focus.link);
  wl_list_remove (&bridge->keyboard_focus.link);
  if (bridge->constraints)
    wl_list_remove (&bridge->new_constraint.link);
  if (bridge->relative)
    wl_list_remove (&bridge->new_relative.link);

  g_clear_pointer (&bridge->relative_pointer, zwp_relative_pointer_v1_destroy);
  g_clear_pointer (&bridge->relative_manager, zwp_relative_pointer_manager_v1_destroy);
  g_clear_pointer (&bridge->constraint_manager, zwp_pointer_constraints_v1_destroy);
  wl_registry_destroy (bridge->registry);
  g_free (bridge);
}

#endif
