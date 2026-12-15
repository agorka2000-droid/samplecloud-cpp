#pragma once
// The API objects a client needs, with the fields a sampler or browser uses. Every object keeps the
// whole JSON in `raw` for the rest.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace samplecloud
{

/// What can be acquired and downloaded: a whole pack or a single asset.
struct Target
{
    enum class Type
    {
        Pack,
        Asset
    };
    Type type = Type::Pack;
    std::string id; ///< "pck_..." or "ast_..."

    static Target Pack(std::string id) { return {Type::Pack, std::move(id)}; }
    static Target Asset(std::string id) { return {Type::Asset, std::move(id)}; }
    /// From an id: "pck_..." is a pack, anything else an asset.
    static Target FromId(const std::string& id);
    const char* TypeName() const { return type == Type::Pack ? "pack" : "asset"; }
    /// "pack:pck_..." / "asset:ast_..." (the key used in the library state file)
    std::string Key() const { return std::string(TypeName()) + ":" + id; }
};

struct License
{
    std::string id;
    std::string slug;  ///< "cc0-1.0", "cc-by-4.0", ...
    std::string title;
    std::string url;
    bool attributionRequired = false;
};

struct PackRef
{
    std::string id;
    std::string slug;
    std::string title;
    std::string sourceUrl; ///< where the pack comes from (its maker's page for it); may be empty
};

struct Asset
{
    std::string id;
    std::string kind; ///< "sample", "program", "preset"
    std::string title;
    std::string description;
    std::string author;
    std::string authorUrl; ///< the author's page at the source (a Freesound profile, ...); may be empty
    std::string sourceUrl; ///< where this file comes from; may be empty
    std::string publisherName;
    /// "published"; "draft" for sounds not yet published, which only staff see (signed in)
    std::string status;
    bool IsDraft() const { return status == "draft"; }
    std::optional<PackRef> pack;
    std::optional<License> license;
    std::string attribution; ///< credit line to show, empty if none is needed
    std::vector<std::string> tags, genres, instruments, moods;

    // kind == "sample"
    std::string sampleType; ///< "loop", "one_shot"
    int64_t durationMs = 0;
    int sampleRate = 0;
    int bitDepth = 0;
    int channels = 0;
    double bpm = 0;  ///< 0 if unknown
    std::string key; ///< "Am", ... empty if unknown

    // kind == "program"
    std::string programType;   ///< "keygroup", "drum_kit", ...
    std::string programFormat; ///< "sfz"
    int zoneCount = 0;

    /// What a download weighs: the file, or a program with its includes and every sample it plays;
    /// 0 if the server did not say.
    int64_t downloadSizeBytes = 0;

    std::string previewMp3Url;     ///< public, no token needed
    /// The lossless web copy (FLAC) a player loads to play the sound in full; public, no token
    /// needed. Every published sample has one; empty for other kinds.
    std::string webAudioUrl;
    std::string webAudioFormat;    ///< "flac"
    int64_t webAudioSizeBytes = 0;
    std::string waveformPeaksUrl;  ///< public JSON with peaks
    std::string artworkUrl;        ///< may be inherited from the pack
    std::string publishedAt;

    nlohmann::json raw;
};

struct Pack
{
    std::string id;
    std::string slug;
    std::string title;
    std::string subtitle;
    std::string description;
    std::string packType;
    std::string publisherName;
    std::string coverUrl;
    std::optional<License> license;
    std::vector<std::string> tags, genres;
    std::string publishedAt;

    nlohmann::json raw;
};

template <class T>
struct Page
{
    std::vector<T> items;
    bool hasMore = false;
    std::string nextCursor;     ///< pass back as the cursor for the next page; empty at the end
    std::optional<int64_t> total;
    /// With AssetQuery::includeFacets: matches per filter value, by facet ("instrument", "genre",
    /// "attribute", "kind", ...). A term counts the matches of its subterms too ("drums" includes
    /// "drums/kick").
    std::map<std::string, std::map<std::string, int64_t>> facets;
};

struct AssetQuery
{
    std::string q;
    std::string kind;       ///< "sample", "program", "preset"
    std::string pack;       ///< pack id or slug
    std::string sampleType; ///< "loop", "one_shot"
    std::vector<std::string> instruments, genres, moods; ///< match any
    std::vector<std::string> tags;                        ///< match all
    /// Terms of the other facets, "facet:term" ("character:bright"). Different facets: all of
    /// them; the same facet: any.
    std::vector<std::string> attributes;
    bool includeFacets = false; ///< fill Page::facets
    bool webAudioOnly = false;  ///< only assets with a web copy (webAudioUrl) to play in full
    std::string sort;       ///< "relevance", "newest", "title", "popular", "pack_order", ...
    std::optional<double> bpmMin, bpmMax;
    std::string key;        ///< "Am"
    int limit = 30;         ///< 1..100
    std::string cursor;
    /// Any other query parameter of GET /v1/assets ("attribute", "no_attribution", ...).
    std::vector<std::pair<std::string, std::string>> extra;
};

/// A term of a taxonomy facet (GET /v1/taxonomy). Terms come in tree order: a term's subterms
/// follow it, one level deeper.
struct TaxonomyTerm
{
    std::string path;  ///< "drums/hihat/open"
    std::string value; ///< what assets store and filters take; attributes carry the facet: "character:bright"
    std::string label; ///< in the requested language
    int depth = 0;     ///< 0 for top-level terms
};

/// A facet: instruments, genres, moods or one of the attribute facets (source, character, ...).
struct TaxonomyFacet
{
    std::string slug;      ///< "instrument", "genre", "character", ...
    std::string label;
    std::string field;     ///< "instruments", "genres", "moods" or "attributes": the search parameter
    std::string selection; ///< "single" or "multi"
    std::vector<std::string> appliesTo; ///< asset kinds
    std::vector<TaxonomyTerm> terms;
    nlohmann::json raw;

    /// The term with this path, or nullptr.
    const TaxonomyTerm* Find(const std::string& path) const;
};

struct PackQuery
{
    std::string q;
    std::string publisher;
    int limit = 24; ///< 1..100
    std::string cursor;
};

struct User
{
    std::string id;
    std::string name;
    std::string handle;
    std::string email; ///< only with the profile:email scope
    std::vector<std::string> scopes;
    nlohmann::json raw;
};

struct Entitlement
{
    std::string id;
    Target target;
    std::string scope;  ///< "full_pack", "single_asset"
    std::string status; ///< "active", "revoked"
    std::string licenseSlug;
    std::string licenseTitle;
    std::string licenseUrl; ///< absolute
    std::string grantedAt;
    nlohmann::json raw;
};

struct LibraryItem
{
    Entitlement entitlement;
    struct PackSummary
    {
        std::string id, slug, title, publisherName, coverUrl;
        int64_t assetCount = 0;
    };
    struct AssetSummary
    {
        std::string id, title, kind, packSlug, packTitle;
    };
    std::optional<PackSummary> pack;
    std::optional<AssetSummary> asset;
};

struct LibraryQuery
{
    int limit = 50; ///< 1..200
    std::string cursor;
    std::string type; ///< "", "pack" or "asset"
    bool includeRevoked = false;
};

struct AcquireResult
{
    Entitlement entitlement;
    bool created = false; ///< false if the user already had it
};

struct ManifestFile
{
    std::string path; ///< relative, "/"-separated, as the server sent it
    std::string url;  ///< short-lived, no token needed
    int64_t sizeBytes = 0;
    std::string sha256; ///< lower-case hex; empty if the server does not know it
    std::string assetId;
    std::string attribution;
    /// "original" (a sound, a program file or a sample it plays) or "include" (a file a program
    /// #includes: it carries the program's asset id but is not a program, even if it ends in .sfz)
    std::string role;

    bool IsInclude() const { return role == "include"; }
};

struct DownloadManifest
{
    Target target;
    std::string entitlementId;
    std::string expiresAt;  ///< ISO 8601
    int64_t expiresAtMs = 0; ///< the same, ms since the Unix epoch
    std::vector<ManifestFile> files;
    std::string zipUrl;
    std::string zipFilename;
    int64_t zipSizeBytes = 0;
    nlohmann::json raw;
};

// --- generation (GET /v1/generation-models, /v1/generations) -------------------------------------

/// One of the values a "choice" parameter takes
struct GenerationParamOption
{
    std::string value; ///< what the request sends: "marcus"
    std::string label; ///< what to show: "Marcus"
    std::string description;
    std::string previewUrl; ///< a short clip to listen to (a voice), absolute; may be empty
};

/// An input a model takes (GenerationModel::params): apps draw their form from these, so new
/// parameters and options show up without an update.
struct GenerationParam
{
    /// The request field. A dotted name is a field of an object: "zones.low" is {"zones": {"low": ...}}
    std::string name;
    /// "text", "number", "choice", "toggle" or "key" ({tonic, scale}); draw an unknown type as text
    std::string type;
    std::string label;
    bool required = false;
    /// null: none (an optional parameter left out lets the model decide); for a required one, what a form starts with
    nlohmann::json defaultValue;
    std::string group; ///< "", "music", "zones" or "advanced" (may stay folded)
    std::string description;
    // text
    bool multiline = false;
    int minLength = 0, maxLength = 0; ///< 0 = no limit given
    std::string placeholder;
    // number
    std::optional<double> min, max, step;
    std::string unit; ///< "s", "BPM", "bars", "keys" or "midi"
    // choice, in the order to show them
    std::vector<GenerationParamOption> options;

    /// The option with this value, or nullptr
    const GenerationParamOption* Option(const std::string& value) const
    {
        for (const auto& o : options)
            if (o.value == value) return &o;
        return nullptr;
    }
};

/// A model sounds can be generated with.
struct GenerationModel
{
    std::string id;    ///< "moss-sfx"
    std::string label; ///< what the user picks: "Sound effect", "One-shot"
    std::string name;  ///< "MOSS-SoundEffect v2.0"
    std::string description;
    bool music = false;  ///< takes bpm, key and time signature
    bool lyrics = false; ///< sings words; GenerationRequest::lyrics is required
    /// makes a playable instrument, one note per zone; GenerationRequest::zones is required and
    /// "{note}" in the prompt becomes each zone's note ("C4"). Listed for the "sfz-player" purpose
    bool instrument = false;
    /// makes loops of whole 4/4 bars: send GenerationRequest::bpm and ::bars instead of seconds
    bool loop = false;
    double minSeconds = 1, maxSeconds = 30, defaultSeconds = 5;
    std::string licenseName, licenseUrl, licenseNote;
    std::vector<std::string> examples; ///< prompt ideas
    /// Every input the model takes, in the order a form shows them (API 2026-12-15). Empty from
    /// servers before that: then the flags above tell what it takes. With params, a model may take
    /// inputs the flags can't describe (the Voice model: voice, delivery, language), and one it
    /// doesn't list is refused (seconds excepted, which a model without it ignores).
    std::vector<GenerationParam> params;
    nlohmann::json raw;

    /// The parameter with this name, or nullptr
    const GenerationParam* Param(const std::string& paramName) const
    {
        for (const auto& p : params)
            if (p.name == paramName) return &p;
        return nullptr;
    }
    /// Whether the model takes this input: by its params, or by the flags from older servers
    /// ("seconds", "lyrics", "bpm", "key", "bars", ...).
    bool Takes(const std::string& paramName) const;
};

/// The zones of an instrument (GenerationModel::instrument). Each zone counts as one generation
/// against the daily limit; takes and round robins are free.
struct GenerationZones
{
    int low = 36, high = 84; ///< MIDI notes of the lowest and highest zone (C4 = 60)
    int step = 3;            ///< keys between zones, 1..12
    int candidates = 4;      ///< takes per zone (1..8); the one most like the other zones is kept
    int roundRobins = 1;     ///< versions of each zone's note, 1..4 (1 = none)

    /// How many zones, and so generations, this makes
    int Count() const { return high < low || step < 1 ? 0 : (high - low) / step + 1; }
};

struct GenerationRequest
{
    std::string model;
    std::string prompt; ///< 3..300 characters, English
    double seconds = 5; ///< within the model's range
    // music models only; empty / 0 = the model chooses
    int bpm = 0;               ///< 40..220
    std::string keyTonic;      ///< "C", "C#", "Db", ... "B"
    std::string keyScale;      ///< "major" or "minor" (with keyTonic)
    std::string timeSignature; ///< "2", "3", "4" or "6"
    std::string lyrics;        ///< for models with lyrics
    int bars = 0;              ///< loop models: whole 4/4 bars at bpm, sent instead of seconds
    std::optional<int64_t> seed; ///< the same seed and request give the same sound; empty = random
    std::optional<GenerationZones> zones; ///< for an instrument model
    /// More of the model's params by name, e.g. {"voice": "marcus", "delivery": "shout"}; a dotted
    /// name goes into an object ("zones.low"). Sent as they are, after the fields above, so a value
    /// here wins over one of them.
    nlohmann::json extra = nlohmann::json::object();
};

/// A zone of a finished instrument
struct GenerationZone
{
    int key = 60;           ///< the MIDI note it was made at: pitch_keycenter
    std::string note;       ///< "C4"
    int lokey = 0, hikey = 127; ///< the keys it covers
    int cents = 0;          ///< how far the note is off: tune by minus this
    int64_t seed = 0;
    double distanceDb = 0;  ///< timbre distance to the other zones
    std::vector<std::string> audioUrls; ///< the note, then its round robins; signed, valid for an hour
};

struct Generation
{
    std::string id; ///< "gen_..."
    std::string model, modelLabel, modelName;
    std::string prompt;
    double seconds = 0;          ///< as requested
    std::optional<int64_t> seed; ///< the seed used, once known
    std::string status;          ///< "queued", "running", "done", "failed", "expired"
    std::string error;           ///< why it failed
    int queuePosition = 0;       ///< while queued: 1 = next; 0 = unknown
    int64_t elapsedMs = -1, typicalMs = -1; ///< while running: time so far, how long runs usually take (-1 = unknown)
    int progressDone = -1, progressTotal = -1; ///< a running instrument: takes made so far, and in all (-1 = unknown)
    int64_t durationMs = 0;
    int sampleRate = 0;
    int64_t sizeBytes = 0;
    std::string audioUrl; ///< WAV, signed, valid for an hour; get the generation again for a fresh link
    std::string assetId;  ///< the library sound, once published
    /// The result as an unlisted sound of the user, made when the run finishes: a kit can use it
    /// and it can go into the user's packs without uploading anything.
    std::string privateAssetId;
    int bpm = 0, bars = 0; ///< as requested (music and loop models)
    std::vector<GenerationZone> zones; ///< a finished instrument; empty for a single sound
    std::string createdAt;
    nlohmann::json raw;

    bool Done() const { return status == "done"; }
    /// Queued or running: poll again.
    bool Pending() const { return status == "queued" || status == "running"; }
};

struct GenerationUsage
{
    int usedToday = 0, dailyLimit = 0; ///< generations started in the last 24 hours, and the limit
    int pending = 0, maxPending = 0;   ///< queued or running now, and the limit
};

struct GenerationList
{
    std::vector<Generation> items; ///< newest first
    GenerationUsage usage;
};

/// The user's own rating of a sound or pack (GET /v1/me/ratings): private stars and a public vote.
struct UserRating
{
    std::string targetType; ///< "asset" or "pack"
    std::string targetId;
    int stars = 0; ///< 1..5; 0 = none
    int vote = 0;  ///< 1 like, -1 dislike, 0 none
    std::string updatedAt;
};

/// A rating after a change: the user's stars and vote, and the target's public likes now.
struct RatingResult
{
    int stars = 0;
    int vote = 0;
    int likes = 0;
};

/// A pack of the user's own sounds (GET /v1/me/packs): generations, sounds uploaded for kits,
/// presets. Not part of the catalog; its page is url.
struct UserPack
{
    std::string id; ///< "pck_..."
    std::string slug;
    std::string url; ///< its page on the site
    std::string title;
    std::string description;
    std::string visibility; ///< "private", "unlisted", "public"; empty when a moderator took it down
    std::string coverUrl;
    int itemCount = 0;
    bool containsAsset = false; ///< with ListMyPacks(assetId): whether that sound is in it
    std::string createdAt, updatedAt;
    nlohmann::json raw;
};

/// What adding sounds to a pack did (asset ids).
struct UserPackAddResult
{
    std::vector<std::string> added, present, skipped; ///< skipped: not the user's own
};

// Parsers, public for hosts that call the API through their own code. They never throw: missing
// or mistyped fields stay empty.
GenerationModel ParseGenerationModel(const nlohmann::json& j);
Generation ParseGeneration(const nlohmann::json& j);
Asset ParseAsset(const nlohmann::json& j);
Pack ParsePack(const nlohmann::json& j);
UserPack ParseUserPack(const nlohmann::json& j);
TaxonomyFacet ParseTaxonomyFacet(const nlohmann::json& j);
User ParseUser(const nlohmann::json& j);
Entitlement ParseEntitlement(const nlohmann::json& j, const std::string& siteBase);
LibraryItem ParseLibraryItem(const nlohmann::json& j, const std::string& siteBase);
DownloadManifest ParseManifest(const nlohmann::json& j);

/// "2026-12-05T10:20:30.123Z" (or with an offset) -> ms since the Unix epoch; 0 if invalid.
int64_t ParseIsoTime(const std::string& s);
/// ms since the Unix epoch -> "2026-12-05T10:20:30.123Z"
std::string FormatIsoTime(int64_t ms);

} // namespace samplecloud
