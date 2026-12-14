// Parsers of the kit objects (samplecloud/kits.h).

#include "samplecloud/kits.h"

#include "json_util.h"

namespace samplecloud
{

using detail::Field;
using detail::Int;
using detail::Num;
using detail::Obj;
using detail::Str;
using nlohmann::json;

KitSummary ParseKitSummary(const json& j)
{
    KitSummary k;
    k.id = Str(j, "id");
    k.title = Str(j, "title");
    k.description = Str(j, "description");
    k.visibility = Str(j, "visibility");
    const json& o = Obj(j, "owner");
    k.owner.id = Str(o, "id");
    k.owner.name = Str(o, "name");
    k.owner.handle = Str(o, "handle");
    k.padCount = int(Int(j, "pad_count"));
    k.createdAt = Str(j, "created_at");
    k.updatedAt = Str(j, "updated_at");
    k.raw = j;
    return k;
}

KitSound ParseKitSound(const json& j)
{
    KitSound s;
    s.id = Str(j, "id");
    s.title = Str(j, "title");
    s.status = Str(j, "status");
    s.packTitle = Str(Obj(j, "pack"), "title");
    s.publisher = Str(j, "publisher");
    s.instruments = detail::Strings(j, "instruments");
    s.instrumentPaths = detail::Strings(j, "instrument_paths");
    s.sampleType = Str(j, "sample_type");
    s.durationMs = Int(j, "duration_ms");
    s.bpm = Num(j, "bpm");
    s.key = Str(j, "key");
    s.audioUrl = Str(j, "audio");
    s.previewUrl = Str(j, "preview");
    s.sizeBytes = Int(j, "size_bytes");
    s.raw = j;
    return s;
}

Kit ParseKit(const json& j)
{
    Kit k;
    k.summary = ParseKitSummary(j);
    if (const json* d = Field(j, "data"); d && d->is_object()) k.data = *d;
    k.editable = detail::Bool(j, "editable");
    if (const json* s = Field(j, "sounds"); s && s->is_object())
        for (auto it = s->begin(); it != s->end(); ++it)
        {
            if (it->is_object())
                k.sounds[it.key()] = ParseKitSound(*it);
            else
                k.sounds[it.key()] = std::nullopt;
        }
    if (const json* u = Field(j, "unavailable"); u && u->is_object())
        for (auto it = u->begin(); it != u->end(); ++it) k.unavailable[it.key()] = Str(*it, "reason", "removed");
    k.raw = j;
    return k;
}

std::string KitPageUrl(const std::string& siteBase, const std::string& kitId)
{
    std::string base = siteBase;
    while (!base.empty() && base.back() == '/') base.pop_back();
    return base + "/pads?kit=" + kitId;
}

KitUpload ParseKitUpload(const json& j)
{
    KitUpload u;
    u.raw = j;
    u.id = Str(j, "id");
    u.status = Str(j, "status");
    u.error = Str(j, "error");
    u.assetId = Str(j, "asset_id");
    u.usedBytes = Int(j, "used_bytes");
    u.quotaBytes = Int(j, "quota_bytes");
    return u;
}

} // namespace samplecloud
