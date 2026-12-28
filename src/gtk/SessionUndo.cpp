#include "SessionUndo.h"
#include "TextFormat.h"
#include "../EditorHistory.h"

namespace
{
constexpr size_t maxUndoBytes = 1024 * 1024;
constexpr int maxUndoActions = 8192;

std::string fingerprint(Scintilla::ScintillaCall& editor)
{
    return contentDigest({static_cast<const char*>(editor.CharacterPointer()), static_cast<size_t>(editor.Length())});
}
}

std::string sessionUndoHistory(Scintilla::ScintillaCall& editor)
{
    int count = editor.UndoActions();
    if (count <= 0 || count > maxUndoActions || editor.UndoSequence() != 0) return {};
    size_t remaining = maxUndoBytes;
    for (int i = 0; i < count; ++i)
    {
        auto bytes = static_cast<size_t>(editor.UndoActionText(i, nullptr));
        if (bytes > remaining) return {};
        remaining -= bytes;
    }
    GVariantBuilder edits;
    g_variant_builder_init(&edits, G_VARIANT_TYPE("a(ixs)"));
    for (int i = 0; i < count; ++i)
    {
        int type = editor.UndoActionType(i);
        if (!EditorHistory::IsTextAction(type))
        {
            g_variant_builder_clear(&edits);
            return {};
        }
        auto bytes = editor.UndoActionText(i);
        auto* encoded = g_base64_encode(reinterpret_cast<const guchar*>(bytes.data()), bytes.size());
        g_variant_builder_add(&edits, "(ixs)", type, static_cast<gint64>(editor.UndoActionPosition(i)), encoded);
        g_free(encoded);
    }
    auto* value = g_variant_ref_sink(g_variant_new("(siiiia(ixs))", fingerprint(editor).c_str(),
        editor.UndoCurrent(), editor.UndoSavePoint(), editor.UndoDetach(), editor.UndoTentative(), &edits));
    auto* serialized = g_variant_print(value, FALSE);
    std::string result(serialized);
    g_free(serialized);
    g_variant_unref(value);
    return result;
}

bool restoreSessionUndo(Scintilla::ScintillaCall& editor, const std::string& history)
{
    if (history.empty() || history.size() > 2 * maxUndoBytes) return false;
    auto* value = g_variant_parse(G_VARIANT_TYPE("(siiiia(ixs))"), history.c_str(), nullptr, nullptr, nullptr);
    if (!value) return false;
    int current, savePoint, detach, tentative;
    const char* hash;
    GVariantIter* iterator;
    g_variant_get(value, "(&siiiia(ixs))", &hash, &current, &savePoint, &detach, &tentative, &iterator);
    auto count = g_variant_iter_n_children(iterator);
    bool valid = count <= maxUndoActions && EditorHistory::ValidIndices(count, current, savePoint, tentative, detach) &&
                 fingerprint(editor) == hash;
    std::vector<EditorHistory::Action> edits;
    int type;
    gint64 position;
    const char* encoded;
    while (valid && g_variant_iter_next(iterator, "(ix&s)", &type, &position, &encoded))
    {
        if (!EditorHistory::IsTextAction(type) || position < 0 || position > G_MAXSSIZE)
        {
            valid = false;
            break;
        }
        gsize size;
        auto* bytes = g_base64_decode(encoded, &size);
        // GLib skips invalid input, so require a lossless round trip.
        auto* canonical = g_base64_encode(bytes, size);
        valid = size && g_str_equal(canonical, encoded);
        if (valid)
            edits.push_back({type, static_cast<Scintilla::Position>(position), {reinterpret_cast<char*>(bytes), size}});
        g_free(canonical);
        g_free(bytes);
    }
    g_variant_iter_free(iterator);
    g_variant_unref(value);
    return valid && EditorHistory::Restore(editor, edits, current, savePoint, tentative, detach);
}
