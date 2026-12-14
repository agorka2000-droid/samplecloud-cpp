#pragma once
// Kits of the sample.cloud pads instrument (https://sample.cloud/pads): 4 banks x 16 pads, each pad
// pointing at a catalog sample with its own note, envelope and playback settings.
//
// The kit's pads are kept as the JSON the site stores (KitDataSchema in the SampleCloud repository,
// packages/core/src/catalog/kits.ts): {"version":1,"volume":0.8,"bpm":120,"seq":{...},
// "banks":[{"pads":[{"asset_id":"ast_...","note":36,"gain_db":0,...}]}]}. The library hands it
// over as it is, so a client keeps fields it does not know (the sequencer pattern) when it saves.
//
// Endpoints (Client::ListKits and the others): the public API /v1/kits. Public and unlisted kits
// open without signing in; the user's own kits need library:read, saving and uploads library:write.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace samplecloud
{

struct KitOwner
{
    std::string id;
    std::string name;
    std::string handle; ///< may be empty
};

/// A kit in a list.
struct KitSummary
{
    std::string id; ///< "kit_..."
    std::string title;
    std::string description;
    std::string visibility; ///< "private", "unlisted", "public"
    KitOwner owner;
    int padCount = 0; ///< pads with a sound
    std::string createdAt, updatedAt;
    nlohmann::json raw;
};

/// What a pad needs to show and load a sound of a kit.
struct KitSound
{
    std::string id;
    std::string title;
    std::string status;
    std::string packTitle;
    std::string publisher;
    std::vector<std::string> instruments;     ///< labels to show ("Kick")
    std::vector<std::string> instrumentPaths; ///< tag paths ("drums/kick"): what the pad plays, its colour on the site
    std::string sampleType; ///< "loop", "one_shot" or empty
    int64_t durationMs = 0;
    double bpm = 0;  ///< 0 if unknown
    std::string key; ///< "F#m", empty if unknown
    std::string audioUrl;   ///< the lossless web copy (FLAC), public; may be empty
    std::string previewUrl; ///< MP3 preview, public; may be empty
    int64_t sizeBytes = 0;  ///< of the web copy
    nlohmann::json raw;
};

/// One kit with its pads and the sounds it uses.
struct Kit
{
    KitSummary summary;
    /// The pads: the site's KitData JSON (see the top of this file).
    nlohmann::json data;
    /// True when the signed-in user owns it (may save over it).
    bool editable = false;
    /// Every sound id the kit uses; empty (nullopt) for a sound this viewer may not play.
    std::map<std::string, std::optional<KitSound>> sounds;
    /// Why a sound can't be played: "sign_in", "unreleased" or "removed".
    std::map<std::string, std::string> unavailable;
    nlohmann::json raw;
};

struct KitQuery
{
    /// "mine" (needs a session) or "public".
    std::string scope = "public";
    int limit = 50; ///< 1..100
    int offset = 0;
};

/// What a kit is saved as. For an update, empty fields are left as they are (data: null).
struct KitInput
{
    std::string title;      ///< 1..120 characters
    std::string visibility; ///< "private", "unlisted", "public"
    nlohmann::json data;    ///< KitData
    std::optional<std::string> description;
};

/// A sound of the user's own uploaded for a kit (Client::UploadKitSound).
struct KitUpload
{
    std::string id;      ///< "upl_..."
    std::string status;  ///< "awaiting_upload", "uploaded", "processing", "ready", "failed"
    std::string error;   ///< why it failed
    std::string assetId; ///< the sound to put on a pad, once ready
    int64_t usedBytes = 0, quotaBytes = 0; ///< the user's uploads and their limit, when the server said
    nlohmann::json raw;
};

KitSummary ParseKitSummary(const nlohmann::json& j);
KitSound ParseKitSound(const nlohmann::json& j);
Kit ParseKit(const nlohmann::json& j);
KitUpload ParseKitUpload(const nlohmann::json& j);

/// The kit on the site: "https://sample.cloud/pads?kit=kit_..." (siteBase: Client::AuthBase()).
std::string KitPageUrl(const std::string& siteBase, const std::string& kitId);

} // namespace samplecloud
