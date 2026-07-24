/*
 * Casilda Clipboard Integration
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
 *   Juan Pablo Ugarte <juanpablougarte@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-only
 */

#define WLR_USE_UNSTABLE 1
#define _POSIX_C_SOURCE 200809L

#include <fcntl.h>
#include <glib-unix.h>
#include <gio/gunixinputstream.h>
#include <wlr/types/wlr_data_device.h>
#include "casilda-private.h"

typedef struct
{
  struct wlr_data_source base;
  GdkClipboard *clipboard;
  GStrv mimes;
} CasildaDataSource;

typedef struct
{
  GdkClipboard *clipboard;
  gchar *mime_type;
  GByteArray *result;
  guchar buffer[4096];
  gint fd;
} ClipboardData;

static ClipboardData *
clipboard_data_new (GdkClipboard *clipboard, const gchar *mime_type, gint fd)
{
  ClipboardData *data = g_new0 (ClipboardData, 1);

  data->clipboard = g_object_ref (clipboard);
  data->mime_type = g_strdup (mime_type);
  data->result = g_byte_array_new ();
  data->fd = fd;

  return data;
}

static void
clipboard_data_free (ClipboardData *data)
{
  g_object_unref (data->clipboard);
  g_free (data->mime_type);
  g_byte_array_free (data->result, TRUE);
  if (data->fd)
    close (data->fd);

  g_free (data);
}

static void
on_clipboard_send_read_all_done (GObject *stream, GAsyncResult *result, gpointer userdata)
{
  ClipboardData *data = userdata;
  gsize bytes_read;

  g_input_stream_read_all_finish (G_INPUT_STREAM (stream), result, &bytes_read, NULL);

  if (bytes_read)
    {
      write (data->fd, data->buffer, bytes_read);
      g_input_stream_read_all_async (G_INPUT_STREAM (stream),
                                     data->buffer,
                                     sizeof (data->buffer),
                                     G_PRIORITY_DEFAULT,
                                     NULL,
                                     on_clipboard_send_read_all_done,
                                     data);
    }
  else
    {
      clipboard_data_free (data);
      g_object_unref (stream);
    }
}

static void
on_clipboard_send_read_done (G_GNUC_UNUSED GObject *obj, GAsyncResult *result, gpointer userdata)
{
  ClipboardData *data = userdata;
  GInputStream *stream = gdk_clipboard_read_finish (data->clipboard, result, NULL, NULL);

  if (!stream)
    {
      clipboard_data_free (data);
      return;
    }

  g_input_stream_read_all_async (stream,
                                 data->buffer,
                                 sizeof(data->buffer),
                                 G_PRIORITY_DEFAULT,
                                 NULL,
                                 on_clipboard_send_read_all_done,
                                 data);
}


static void
casilda_data_source_send (struct wlr_data_source *data_source, const char *mime_type, int32_t fd)
{
  CasildaDataSource *source = (CasildaDataSource *)data_source;
  const gchar *mimes[2] = { mime_type, NULL };

  if (!g_strv_contains ((const gchar * const*)source->mimes, mime_type))
    return;

  ClipboardData *data = clipboard_data_new (source->clipboard, mime_type, fd);
  gdk_clipboard_read_async (source->clipboard,
                            mimes,
                            G_PRIORITY_DEFAULT,
                            NULL,
                            on_clipboard_send_read_done,
                            data);
}


static void
casilda_data_source_destroy (struct wlr_data_source *source)
{
  CasildaDataSource *data_source = (CasildaDataSource *)source;

  g_object_unref (data_source->clipboard);
  g_strfreev (data_source->mimes);
  g_free (data_source);
}

static const struct wlr_data_source_impl casilda_data_source_impl = {
  .send = casilda_data_source_send,
  .destroy = casilda_data_source_destroy,
};


static struct wlr_data_source *
casilda_data_source_new (GdkClipboard *clipboard)
{
  CasildaDataSource *source = g_new0 (CasildaDataSource, 1);
  GdkContentFormats *formats = gdk_clipboard_get_formats (clipboard);

  wlr_data_source_init (&source->base, &casilda_data_source_impl);
  source->clipboard = g_object_ref (clipboard);
  source->mimes = g_strdupv ((GStrv) gdk_content_formats_get_mime_types (formats, NULL));

  for (gchar **mime = source->mimes; mime && *mime; mime++)
    {
      char **dst = wl_array_add (&source->base.mime_types, sizeof(char *));
      *dst = g_strdup (*mime);
    }

  return &source->base;
}

void
casilda_clipboard_seat_set_selection (GdkClipboard *clipboard, struct wlr_seat *seat)
{
  struct wlr_data_source *source = casilda_data_source_new (clipboard);
  wlr_seat_set_selection (seat, source, wl_display_next_serial (seat->display));
}

static void
on_clipboard_read_done (GObject *source, GAsyncResult *result, gpointer userdata)
{
  ClipboardData *data = userdata;
  gsize bytes_read;

  g_input_stream_read_all_finish (G_INPUT_STREAM(source), result, &bytes_read, NULL);

  if (bytes_read)
    {
      data->result = g_byte_array_append (data->result, data->buffer, bytes_read);
      g_input_stream_read_all_async (G_INPUT_STREAM(source),
                                     data->buffer,
                                     sizeof(data->buffer),
                                     G_PRIORITY_DEFAULT,
                                     NULL,
                                     on_clipboard_read_done,
                                     data);
    }
  else
    {
      if (data->mime_type)
        {
          if (g_str_has_prefix (data->mime_type, "text/"))
            {
              data->result = g_byte_array_append (data->result, (const guchar *)"\0", 1);
              gdk_clipboard_set_text (data->clipboard, (gchar *)data->result->data);
            }
          else if (g_str_has_prefix (data->mime_type, "image/"))
            {
              g_autoptr (GBytes) bytes = g_bytes_new_static (data->result->data, data->result->len);
              g_autoptr (GdkTexture) texture = gdk_texture_new_from_bytes (bytes, NULL);

              gdk_clipboard_set_texture (data->clipboard, texture);
            }
        }
      clipboard_data_free (data);
    }
}

void
casilda_clipboard_set_from_data_source (GdkClipboard *clipboard, struct wlr_data_source *source)
{
  	char **mime;

  wl_array_for_each (mime, &source->mime_types)
    {
      GUnixPipe p;

      if (!g_str_has_prefix (*mime, "text/") && !g_str_has_prefix (*mime, "image/"))
        continue;

      if (!g_unix_pipe_open (&p, O_CLOEXEC | O_NONBLOCK, NULL))
        continue;

      /* Write data to pipe */
      wlr_data_source_send (source, *mime, g_unix_pipe_get (&p, G_UNIX_PIPE_END_WRITE));

      /* Read data from pipe */
      GInputStream *stream = g_unix_input_stream_new (g_unix_pipe_get (&p, G_UNIX_PIPE_END_READ), TRUE);

      ClipboardData *data = clipboard_data_new (clipboard, *mime, -1);
      g_input_stream_read_all_async (stream,
                                     data->buffer,
                                     sizeof(data->buffer),
                                     G_PRIORITY_DEFAULT,
                                     NULL,
                                     on_clipboard_read_done,
                                     data);
    }
}
