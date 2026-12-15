#include "samplecloud/models.h"

#include "json_util.h"

namespace samplecloud
{

using namespace detail;
using nlohmann::json;

Target Target::FromId(const std::string& id)
{
    return id.rfind("pck_", 0) == 0 ? Pack(id) : Asset(id);
}

namespace
{
std::optional<License> ParseLicense(const json& j)
{
    if (!j.is_object() || j.empty()) return std::nullopt;
    License l;
    l.id = Str(j, "id");
    l.slug = Str(j, "slug");
    l.title = Str(j, "title");
    l.url = Str(j, "url");
    l.attributionRequired = Bool(j, "attribution_required");
    return l;
}

std::string ImageUrl(const json& j)
{
    return j.is_object() ? Str(j, "url") : (j.is_string() ? j.get<std::string>() : std::string());
}

std::string Absolute(const std::string& url, const std::string& siteBase)
{
    if (url.empty() || url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0) return url;
    return siteBase + (url[0] == '/' ? "" : "/") + url;
}
} // namespace

Asset ParseAsset(const json& j)
{
    Asset a;
    a.raw = j;
    a.id = Str(j, "id");
    a.kind = Str(j, "kind");
    a.title = Str(j, "title");
    a.description = Str(j, "description");
    a.author = Str(j, "author");
    a.authorUrl = Str(j, "author_url");
    a.sourceUrl = Str(j, "source_url");
    a.publisherName = Str(Obj(j, "publisher"), "name");
    a.status = Str(j, "status");
    if (const auto* p = Field(j, "pack"); p && p->is_object())
        a.pack = PackRef{Str(*p, "id"), Str(*p, "slug"), Str(*p, "title"), Str(*p, "source_url")};
    if (const auto* l = Field(j, "license")) a.license = ParseLicense(*l);
    a.attribution = Str(j, "attribution");
    a.tags = Strings(j, "tags");
    a.genres = Strings(j, "genres");
    a.instruments = Strings(j, "instruments");
    a.moods = Strings(j, "moods");

    const json& s = Obj(j, "sample");
    a.sampleType = Str(s, "sample_type");
    a.durationMs = Int(s, "duration_ms");
    a.sampleRate = int(Int(s, "sample_rate"));
    a.bitDepth = int(Int(s, "bit_depth"));
    a.channels = int(Int(s, "channels"));
    const json& music = Obj(s, "music");
    // music.tempo {bpm} and music.key {tonic_spelling, scale}; older responses had music.bpm and music.key "Am"
    a.bpm = Num(Obj(music, "tempo"), "bpm", Num(music, "bpm"));
    if (const auto* k = Field(music, "key"); k && k->is_object())
    {
        const std::string tonic = Str(*k, "tonic_spelling");
        if (!tonic.empty()) a.key = tonic + (Str(*k, "scale").find("minor") != std::string::npos ? "m" : "");
    }
    else
        a.key = Str(music, "key");

    const json& prog = Obj(j, "program");
    a.programType = Str(prog, "program_type");
    a.programFormat = Str(prog, "format");
    a.zoneCount = int(Int(prog, "zone_count"));
    a.downloadSizeBytes = Int(j, "download_size_bytes");

    const json& previews = Obj(j, "previews");
    a.previewMp3Url = Str(previews, "mp3");
    a.waveformPeaksUrl = Str(previews, "waveform_peaks");
    const json& web = Obj(j, "web_audio");
    a.webAudioUrl = Str(web, "url");
    a.webAudioFormat = Str(web, "format");
    a.webAudioSizeBytes = Int(web, "size_bytes");
    if (const auto* art = Field(j, "artwork")) a.artworkUrl = ImageUrl(*art);
    a.publishedAt = Str(j, "published_at");
    return a;
}

Pack ParsePack(const json& j)
{
    Pack p;
    p.raw = j;
    p.id = Str(j, "id");
    p.slug = Str(j, "slug");
    p.title = Str(j, "title");
    p.subtitle = Str(j, "subtitle");
    p.description = Str(j, "description");
    p.packType = Str(j, "pack_type");
    const auto* pub = Field(j, "publisher");
    p.publisherName = pub ? (pub->is_string() ? pub->get<std::string>() : Str(*pub, "name")) : std::string();
    if (const auto* c = Field(j, "cover")) p.coverUrl = ImageUrl(*c);
    if (const auto* l = Field(j, "license")) p.license = ParseLicense(*l);
    p.tags = Strings(j, "tags");
    p.genres = Strings(j, "genres");
    p.publishedAt = Str(j, "published_at");
    return p;
}

TaxonomyFacet ParseTaxonomyFacet(const json& j)
{
    TaxonomyFacet f;
    f.raw = j;
    f.slug = Str(j, "slug");
    f.label = Str(j, "label", f.slug);
    f.field = Str(j, "field");
    f.selection = Str(j, "selection");
    f.appliesTo = Strings(j, "applies_to");
    if (const auto* terms = Field(j, "terms"); terms && terms->is_array())
        for (const auto& t : *terms)
        {
            TaxonomyTerm term;
            term.path = Str(t, "path");
            term.value = Str(t, "value", term.path);
            term.label = Str(t, "label", term.path);
            if (const auto* d = Field(t, "depth"); d && d->is_number()) term.depth = d->get<int>();
            if (!term.path.empty()) f.terms.push_back(std::move(term));
        }
    return f;
}

const TaxonomyTerm* TaxonomyFacet::Find(const std::string& path) const
{
    for (const auto& t : terms)
        if (t.path == path) return &t;
    return nullptr;
}

User ParseUser(const json& j)
{
    User u;
    u.raw = j;
    u.id = Str(j, "id");
    u.name = Str(j, "name");
    u.handle = Str(j, "handle");
    u.email = Str(j, "email");
    u.scopes = Strings(Obj(j, "token"), "scopes");
    return u;
}

GenerationModel ParseGenerationModel(const json& j)
{
    GenerationModel m;
    m.raw = j;
    m.id = Str(j, "id");
    m.label = Str(j, "label");
    m.name = Str(j, "name");
    m.description = Str(j, "description");
    m.music = Bool(j, "music");
    m.lyrics = Bool(j, "lyrics");
    m.instrument = Bool(j, "instrument");
    m.loop = Bool(j, "loop");
    const json& s = Obj(j, "seconds");
    m.minSeconds = Num(s, "min", 1);
    m.maxSeconds = Num(s, "max", 30);
    m.defaultSeconds = Num(s, "default", m.minSeconds);
    const json& l = Obj(j, "license");
    m.licenseName = Str(l, "name");
    m.licenseUrl = Str(l, "url");
    m.licenseNote = Str(l, "note");
    m.examples = Strings(j, "examples");
    if (const auto* params = Field(j, "params"); params && params->is_array())
        for (const auto& pj : *params)
        {
            if (!pj.is_object()) continue;
            GenerationParam p;
            p.name = Str(pj, "name");
            if (p.name.empty()) continue;
            p.type = Str(pj, "type");
            p.label = Str(pj, "label");
            if (p.label.empty()) p.label = p.name;
            p.required = Bool(pj, "required");
            if (const auto* d = Field(pj, "default")) p.defaultValue = *d;
            p.group = Str(pj, "group");
            p.description = Str(pj, "description");
            p.multiline = Bool(pj, "multiline");
            p.minLength = int(Int(pj, "min_length"));
            p.maxLength = int(Int(pj, "max_length"));
            p.placeholder = Str(pj, "placeholder");
            auto opt = [&](const char* key) -> std::optional<double> {
                const auto* f = Field(pj, key);
                return f && f->is_number() ? std::optional<double>(f->get<double>()) : std::nullopt;
            };
            p.min = opt("min");
            p.max = opt("max");
            p.step = opt("step");
            p.unit = Str(pj, "unit");
            if (const auto* options = Field(pj, "options"); options && options->is_array())
                for (const auto& oj : *options)
                {
                    GenerationParamOption o;
                    o.value = Str(oj, "value");
                    o.label = Str(oj, "label");
                    if (o.label.empty()) o.label = o.value;
                    o.description = Str(oj, "description");
                    o.previewUrl = Str(oj, "preview_url");
                    p.options.push_back(std::move(o));
                }
            m.params.push_back(std::move(p));
        }
    return m;
}

bool GenerationModel::Takes(const std::string& paramName) const
{
    if (!params.empty()) return Param(paramName) != nullptr;
    if (paramName == "prompt" || paramName == "seed") return true;
    if (paramName == "seconds") return !loop;
    if (paramName == "lyrics") return lyrics;
    if (paramName == "bpm") return music || loop;
    if (paramName == "bars") return loop;
    if (paramName == "key" || paramName == "time_signature") return music;
    if (paramName.rfind("zones", 0) == 0) return instrument;
    return false;
}

Generation ParseGeneration(const json& j)
{
    Generation g;
    g.raw = j;
    g.id = Str(j, "id");
    g.model = Str(j, "model");
    g.modelLabel = Str(j, "model_label");
    g.modelName = Str(j, "model_name");
    g.prompt = Str(j, "prompt");
    g.seconds = Num(Obj(j, "params"), "seconds");
    if (const auto* seed = Field(j, "seed"); seed && seed->is_number()) g.seed = Int(j, "seed");
    g.status = Str(j, "status");
    g.error = Str(j, "error");
    g.queuePosition = int(Int(j, "queue_position"));
    if (Field(j, "progress"))
    {
        const json& p = Obj(j, "progress");
        g.elapsedMs = Int(p, "elapsed_ms", -1);
        g.typicalMs = Int(p, "typical_ms", -1);
        g.progressDone = int(Int(p, "done", -1));
        g.progressTotal = int(Int(p, "total", -1));
    }
    g.durationMs = Int(j, "duration_ms");
    g.sampleRate = int(Int(j, "sample_rate"));
    g.sizeBytes = Int(j, "size_bytes");
    g.audioUrl = Str(j, "audio_url");
    g.assetId = Str(j, "asset_id");
    g.privateAssetId = Str(j, "private_asset_id");
    g.bpm = int(Num(Obj(j, "params"), "bpm"));
    g.bars = int(Num(Obj(j, "params"), "bars"));
    if (const auto* zones = Field(j, "zones"); zones && zones->is_array())
        for (const auto& z : *zones)
        {
            GenerationZone zone;
            zone.key = int(Int(z, "key", 60));
            zone.note = Str(z, "note");
            zone.lokey = int(Int(z, "lokey", 0));
            zone.hikey = int(Int(z, "hikey", 127));
            zone.cents = int(Int(z, "cents"));
            zone.seed = Int(z, "seed");
            zone.distanceDb = Num(z, "distance_db");
            zone.audioUrls = Strings(z, "audio_urls");
            g.zones.push_back(std::move(zone));
        }
    g.createdAt = Str(j, "created_at");
    return g;
}

Entitlement ParseEntitlement(const json& j, const std::string& siteBase)
{
    Entitlement e;
    e.raw = j;
    e.id = Str(j, "id");
    const json& t = Obj(j, "target");
    e.target = {Str(t, "type") == "asset" ? Target::Type::Asset : Target::Type::Pack, Str(t, "id")};
    e.scope = Str(j, "scope");
    e.status = Str(j, "status");
    const json& l = Obj(j, "license");
    e.licenseSlug = Str(l, "slug");
    e.licenseTitle = Str(l, "title");
    e.licenseUrl = Absolute(Str(l, "url"), siteBase);
    e.grantedAt = Str(j, "granted_at");
    return e;
}

LibraryItem ParseLibraryItem(const json& j, const std::string& siteBase)
{
    LibraryItem item;
    item.entitlement = ParseEntitlement(Obj(j, "entitlement"), siteBase);
    if (const auto* p = Field(j, "pack"); p && p->is_object())
    {
        LibraryItem::PackSummary s;
        s.id = Str(*p, "id");
        s.slug = Str(*p, "slug");
        s.title = Str(*p, "title");
        const auto* pub = Field(*p, "publisher");
        s.publisherName = pub ? (pub->is_string() ? pub->get<std::string>() : Str(*pub, "name")) : std::string();
        s.assetCount = Int(*p, "asset_count");
        if (const auto* c = Field(*p, "cover")) s.coverUrl = ImageUrl(*c);
        item.pack = s;
    }
    if (const auto* a = Field(j, "asset"); a && a->is_object())
    {
        LibraryItem::AssetSummary s;
        s.id = Str(*a, "id");
        s.title = Str(*a, "title");
        s.kind = Str(*a, "kind");
        const json& pk = Obj(*a, "pack");
        s.packSlug = Str(pk, "slug");
        s.packTitle = Str(pk, "title");
        item.asset = s;
    }
    return item;
}

DownloadManifest ParseManifest(const json& j)
{
    DownloadManifest m;
    m.raw = j;
    const json& t = Obj(j, "target");
    m.target = {Str(t, "type") == "asset" ? Target::Type::Asset : Target::Type::Pack, Str(t, "id")};
    m.entitlementId = Str(j, "entitlement_id");
    m.expiresAt = Str(j, "expires_at");
    m.expiresAtMs = ParseIsoTime(m.expiresAt);
    if (const auto* files = Field(j, "files"); files && files->is_array())
    {
        for (const auto& f : *files)
        {
            ManifestFile mf;
            mf.path = Str(f, "path");
            mf.url = Str(f, "url");
            mf.sizeBytes = Int(f, "size_bytes");
            mf.sha256 = Str(f, "sha256");
            for (char& c : mf.sha256)
                if (c >= 'A' && c <= 'F') c = char(c - 'A' + 'a');
            mf.assetId = Str(f, "asset_id");
            mf.attribution = Str(f, "attribution");
            mf.role = Str(f, "role");
            m.files.push_back(std::move(mf));
        }
    }
    const json& zip = Obj(j, "zip");
    m.zipUrl = Str(zip, "url");
    m.zipFilename = Str(zip, "filename");
    m.zipSizeBytes = Int(zip, "size_bytes");
    return m;
}

UserPack ParseUserPack(const json& j)
{
    UserPack p;
    p.id = Str(j, "id");
    p.slug = Str(j, "slug");
    p.url = Str(j, "url");
    p.title = Str(j, "title");
    p.description = Str(j, "description");
    p.visibility = Str(j, "visibility");
    if (const auto* c = Field(j, "cover")) p.coverUrl = ImageUrl(*c);
    p.itemCount = int(Int(j, "item_count"));
    p.containsAsset = Bool(j, "contains_asset");
    p.createdAt = Str(j, "created_at");
    p.updatedAt = Str(j, "updated_at");
    p.raw = j;
    return p;
}

} // namespace samplecloud
