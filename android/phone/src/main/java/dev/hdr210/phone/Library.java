package dev.hdr210.phone;

import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/** Private SAF history, not a media scanner. Only an explicit document pick requests lasting access. */
final class Library {
    private static final int READ = Intent.FLAG_GRANT_READ_URI_PERMISSION;
    private final SharedPreferences storage;
    private final ContentResolver resolver;
    private final ArrayList<Entry> recent = new ArrayList<>();

    static final class Entry {
        final String uri, title;
        final long position, duration;

        Entry(String uri, String title, long position, long duration) {
            this.uri = uri;
            this.title = PlaybackPolicy.title(title);
            this.position = position;
            this.duration = duration;
        }
    }

    Library(Context context) {
        storage = context.getSharedPreferences("playback-v1", Context.MODE_PRIVATE);
        resolver = context.getApplicationContext().getContentResolver();
        try {
            JSONArray items = new JSONArray(storage.getString("recent", "[]"));
            for (int i = 0; i < Math.min(PlaybackPolicy.MAX_RECENT, items.length()); i++) {
                JSONObject o = items.optJSONObject(i);
                if (o != null && content(Uri.parse(o.optString("u")))) {
                    recent.add(new Entry(o.optString("u"), o.optString("t"),
                            Math.max(0, o.optLong("p")), o.optLong("d", -1)));
                }
            }
        } catch (JSONException ignored) { /* Invalid private state must not block new playback. */ }
    }

    static boolean content(Uri uri) {
        return uri != null && ContentResolver.SCHEME_CONTENT.equals(uri.getScheme())
                && uri.getAuthority() != null && !uri.getAuthority().isEmpty();
    }

    String title(Uri uri) {
        try (Cursor c = resolver.query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && c.getColumnCount() > 0) {
                return PlaybackPolicy.title(c.getString(0));
            }
        } catch (RuntimeException ignored) { /* Name is optional even for readable streams. */ }
        return PlaybackPolicy.title(null);
    }

    List<Entry> recent() { return new ArrayList<>(recent); }

    Entry find(String uri) {
        for (Entry entry : recent) if (entry.uri.equals(uri)) return entry;
        return null;
    }

    boolean persist(Uri uri, int flags) {
        if ((flags & READ) != 0 && (flags & Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION) != 0) {
            try {
                resolver.takePersistableUriPermission(uri, READ);
                return true;
            } catch (RuntimeException ignored) { /* Some providers issue temporary access only. */ }
        }
        return find(uri.toString()) != null;
    }

    void record(Entry entry) {
        recent.removeIf(saved -> saved.uri.equals(entry.uri));
        recent.add(0, entry);
        while (recent.size() > PlaybackPolicy.MAX_RECENT) release(recent.remove(recent.size()-1));
        write();
    }

    void forget(Entry entry) {
        recent.remove(entry);
        release(entry);
        write();
    }

    void clear() {
        for (Entry e : recent) release(e);
        recent.clear();
        write();
    }

    private void release(Entry saved) {
        try {
            resolver.releasePersistableUriPermission(Uri.parse(saved.uri), READ);
        } catch (RuntimeException ignored) { /* Deleted or revoked. */ }
    }

    private void write() {
        JSONArray array = new JSONArray();
        for (Entry item : recent) {
            try {
                array.put(new JSONObject().put("u", item.uri).put("t", item.title)
                        .put("p", item.position).put("d", item.duration));
            } catch (JSONException impossible) { throw new AssertionError(impossible); }
        }
        storage.edit().putString("recent", array.toString()).apply();
    }
}
