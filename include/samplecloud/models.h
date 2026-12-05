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

// Parsers, public for hosts that call the API through their own code. They never throw: missing
// or mistyped fields stay empty.
Asset ParseAsset(const nlohmann::json& j);
Pack ParsePack(const nlohmann::json& j);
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
