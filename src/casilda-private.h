/*
 * Casilda Private Functions
 *
 * Copyright (C) 2026  Juan Pablo Ugarte
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License.
 *
 * library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Authors:
 *   Val Packett <val@packett.cool>
 *
 * SPDX-License-Identifier: LGPL-2.1-only
 */

#pragma once

#include <gtk/gtk.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_seat.h>

G_GNUC_INTERNAL
void casilda_buffer_configure_shm (struct wl_display *wl_display);

G_GNUC_INTERNAL
void casilda_buffer_configure_dmabuf (struct wl_display *wl_display);

G_GNUC_INTERNAL
GdkTexture *casilda_buffer_texture_from_wlr (struct wlr_buffer *buffer, pixman_region32_t *damage, GdkTexture *prev);

G_GNUC_INTERNAL
void casilda_clipboard_seat_set_selection (GdkClipboard *clipboard, struct wlr_seat *seat);

G_GNUC_INTERNAL
void casilda_clipboard_set_from_data_source (GdkClipboard *clipboard, struct wlr_data_source *source);
