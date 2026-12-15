#pragma once
// samplecloud::Client: the sample.cloud API for desktop apps and plugins.
//
//   ClientConfig cfg;
//   cfg.clientId = "app_...";                       // your OAuth client (public, no secret)
//   cfg.tokenStore = MakeDefaultTokenStore("My App");
//   Client client(cfg);
//
//   if (!client.IsSignedIn()) {
//       auto da = client.StartDeviceAuthorization(); // show da->userCode, open da->verificationUriComplete
//       client.WaitForDeviceAuthorization(*da, &cancel);
//   }
//   auto page = client.SearchAssets({.q = "piano", .kind = "program"});
//   client.Acquire(Target::Pack("pck_..."), /*acceptTerms*/ false);
//   LocalLibrary lib(LocalLibrary::DefaultRoot(), client.ApiBase());
//   auto installed = client.Install(Target::Pack("pck_..."), lib, {});
//
// Every call blocks: run them on a worker thread, never on an audio thread. A Client is safe to
// use from several threads at once; token refresh is serialized and shared with other processes
// through the token store.

#include "samplecloud/auth.h"
#include "samplecloud/http.h"
#include "samplecloud/kits.h"
#include "samplecloud/library.h"
#include "samplecloud/models.h"
#include "samplecloud/result.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace samplecloud
{

/// Version of this library.
const char* LibraryVersion();
/// The API version this library was written against (sent as SampleCloud-Version).
const char* ApiVersion();

struct ClientConfig
{
    /// API base; a trailing "/" or "/v1" is ignored.
    std::string apiBase = "https://api.sample.cloud";
    /// OAuth server and site; empty = derived from apiBase ("api.sample.cloud" -> "https://sample.cloud").
    std::string authBase;
    /// OAuth client id of the app ("app_..."), registered as a public client. Needed to sign in.
    std::string clientId;
    std::string scopes = "profile:read catalog:read library:read library:write downloads";
    /// Product token for User-Agent, e.g. "SampleCloudPlayer/0.2.0"; the library appends its own.
    std::string userAgent;
    /// Shown in the user's list of signed-in devices; empty = the computer name.
    std::string deviceName;

    std::shared_ptr<HttpTransport> transport;   ///< empty = MakeDefaultTransport()
    std::shared_ptr<TokenStore> tokenStore;     ///< empty = in memory only

    /// Clock and sleep, replaceable in tests. sleep returns false if cancelled.
    std::function<int64_t()> nowMs;
    std::function<bool(int ms, const std::atomic<bool>* cancel)> sleep;
};

struct DownloadProgress
{
    int totalFiles = 0;
    int finishedFiles = 0; ///< downloaded + skipped + failed
    int64_t totalBytes = 0;
    int64_t finishedBytes = 0; ///< includes skipped files and bytes of files in flight
    std::string currentPath;
};

struct DownloadOptions
{
    int parallel = 4;
    /// Called from download threads, at most every ~100 ms per file and once per finished file.
    std::function<void(const DownloadProgress&)> onProgress;
    const std::atomic<bool>* cancel = nullptr;
};

struct FileFailure
{
    std::string path; ///< manifest path
    Error error;
};

struct DownloadReport
{
    int downloaded = 0;
    int skipped = 0; ///< already on disk with the right size and hash
    std::vector<FileFailure> failures;
    /// manifest path -> sha256 of every file that is now on disk
    std::map<std::string, std::string> files;
    bool Complete() const { return failures.empty(); }
};

struct InstallResult
{
    std::filesystem::path folder; ///< absolute folder of the target
    TargetState state;
    DownloadReport report;
    DownloadManifest manifest;

    /// For an asset target: the local file of that asset (the .sfz of a program, the .wav of a
    /// sample). Empty if not found or not downloaded.
    std::filesystem::path MainFile() const;
    /// Every downloaded file with this extension (".sfz"), sorted.
    std::vector<std::filesystem::path> FilesWithExtension(const std::string& ext) const;
};

class Client
{
public:
    explicit Client(ClientConfig config);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    const std::string& ApiBase() const { return m_apiBase; }
    const std::string& AuthBase() const { return m_authBase; }

    // --- sign-in -------------------------------------------------------------------------
    /// True if a session is stored (it may still turn out to be revoked on the next call).
    bool IsSignedIn();
    Result<DeviceAuthorization> StartDeviceAuthorization();
    /// The same with other scopes than ClientConfig::scopes, e.g. a feature that needs one more.
    /// A server that does not allow one of them answers with an OAuth error "invalid_scope".
    Result<DeviceAuthorization> StartDeviceAuthorization(const std::string& scopes);
    /// One poll of the token endpoint. Call no faster than auth.intervalSeconds (it grows when
    /// the server says slow_down). On Approved the tokens are stored.
    Result<DeviceAuthStatus> PollDeviceAuthorization(DeviceAuthorization& auth);
    /// Polls until approved, denied, expired or cancelled. Ok only when approved.
    Result<void> WaitForDeviceAuthorization(DeviceAuthorization& auth, const std::atomic<bool>* cancel = nullptr);
    /// Uses a personal access token ("sc_pat_...") instead of OAuth sign-in.
    Result<void> SignInWithToken(const std::string& personalAccessToken);
    /// Revokes the session on the server (best effort) and forgets it locally.
    Result<void> SignOut();

    // --- account and catalog -------------------------------------------------------------
    Result<User> Me();
    Result<Page<Asset>> SearchAssets(const AssetQuery& query);
    Result<Asset> GetAsset(const std::string& id);
    Result<Page<Pack>> ListPacks(const PackQuery& query);
    Result<Pack> GetPack(const std::string& idOrSlug);
    /// The filter vocabulary: facets and their term trees. lang: "en" (default) or "ru".
    Result<std::vector<TaxonomyFacet>> GetTaxonomy(const std::string& lang = {});

    // --- the user's library --------------------------------------------------------------
    Result<Page<LibraryItem>> Library(const LibraryQuery& query);
    /// Gets a free pack or asset into the user's library. Without acceptTerms, a user who has not
    /// accepted the current terms gets an Api error with code "terms_not_accepted"; show
    /// TermsUrl(error) and call again with acceptTerms = true once they agree.
    Result<AcquireResult> Acquire(const Target& target, bool acceptTerms = false);
    /// Download links for a target the user holds (Api error "not_entitled" otherwise).
    Result<DownloadManifest> CreateDownload(const Target& target);

    /// Favorites: what the user saved for themselves (targetType "asset" or "pack"), newest first,
    /// up to `max` ids over as many pages as it takes.
    Result<std::vector<std::string>> ListFavoriteIds(const std::string& targetType = "asset", int max = 1000);
    Result<void> SetFavorite(const std::string& targetType, const std::string& id, bool favorite);
    /// The user's ratings; vote 1 or -1 lists only likes or dislikes, 0 all. Up to `max` over pages.
    Result<std::vector<UserRating>> ListRatings(const std::string& targetType = "asset", int vote = 0, int max = 2000);
    /// A public like (1), dislike (-1) or none (0) on a public sound or pack; the stars stay. Needs
    /// a confirmed email (Api error "email_not_verified").
    Result<RatingResult> SetVote(const std::string& targetType, const std::string& id, int vote);

    /// Downloads every file of the target into `folder` (manifest paths below it), skipping files
    /// that are already there with the right size and hash. Fetches a fresh manifest when links
    /// expire. Partial failures are listed in the report; the call fails only if no manifest
    /// could be had or it was cancelled.
    Result<DownloadReport> Download(const Target& target, const std::filesystem::path& folder,
                                    const DownloadOptions& options, DownloadManifest* manifestOut = nullptr);

    /// Download into the shared library folder: locks it, picks the target's folder, downloads
    /// and records the result in state.json.
    Result<InstallResult> Install(const Target& target, LocalLibrary& library, const DownloadOptions& options);

    // --- generation (needs the "generate" scope and a confirmed account email) ---------------
    /// The models that are on now; anonymous. `purpose` says what the sounds are for ("sfz-player"):
    /// the server may leave out models that make no sense there. Empty = all.
    Result<std::vector<GenerationModel>> GenerationModels(const std::string& purpose = {});
    /// Queues a generation; poll GetGeneration until it is no longer Pending(). Over the daily or
    /// queue limit: Api error with status 429 and code "daily_limit" or "busy".
    Result<Generation> CreateGeneration(const GenerationRequest& request);
    Result<Generation> GetGeneration(const std::string& id);
    /// The newest generations (limit 1..50) and the account's limits.
    Result<GenerationList> ListGenerations(int limit = 20);
    /// Deletes a finished or failed generation and its audio (409 while running or once published).
    Result<void> DeleteGeneration(const std::string& id);
    /// Downloads the WAV of a finished generation to `file` (through a .part file). Fails with
    /// "expired_link" when the link in `generation` has expired: get the generation again.
    Result<void> DownloadGenerationAudio(const Generation& generation, const std::filesystem::path& file,
                                         const std::atomic<bool>* cancel = nullptr);
    /// Downloads one file of a finished instrument: zone `zone`, version `version` (0 = the note,
    /// 1.. its round robins), getting the generation again when the link has expired.
    Result<void> DownloadGenerationZone(const Generation& generation, size_t zone, size_t version, const std::filesystem::path& file,
                                        const std::atomic<bool>* cancel = nullptr);

    // --- the user's own packs (library:read, changes library:write) ---------------------------
    /// The user's packs, last changed first. With assetId, each says whether that sound is in it.
    Result<std::vector<UserPack>> ListMyPacks(const std::string& assetId = {});
    /// visibility: "private", "unlisted" or "public" (sharing needs a confirmed email). At most 100 packs.
    Result<UserPack> CreateMyPack(const std::string& title, const std::string& description = {},
                                  const std::string& visibility = "private");
    Result<void> DeleteMyPack(const std::string& id);
    /// Adds the user's own sounds (up to 200 ids); others' sounds come back in skipped.
    Result<UserPackAddResult> AddToMyPack(const std::string& packId, const std::vector<std::string>& assetIds);
    /// Adds a generation's sound: the published one if there is one, else its private copy.
    Result<UserPackAddResult> AddGenerationToMyPack(const std::string& packId, const std::string& generationId);

    // --- kits of the pads instrument (samplecloud/kits.h) ---------------------------------
    /// Kits: the user's own ("mine", needs a session) or everybody's public ones.
    Result<std::vector<KitSummary>> ListKits(const KitQuery& query, int* nextOffset = nullptr);
    /// One kit with its pads and sounds: the user's own, or any unlisted or public one. Signed in,
    /// the user's private kits and sounds open too.
    Result<Kit> GetKit(const std::string& id);
    /// Saves a new kit of the user's; returns its id.
    Result<std::string> CreateKit(const KitInput& input);
    /// Saves over a kit of the user's (Api error 403 for someone else's).
    Result<void> UpdateKit(const std::string& id, const KitInput& input);
    Result<void> DeleteKit(const std::string& id);
    /// Uploads a sound of the user's own for their kits (needs a confirmed email; the site's
    /// quota applies): asks for an upload, PUTs the file, completes it and waits up to
    /// `timeoutSeconds` until the server has made an asset of it. Put the returned assetId on a
    /// pad; the sound stays unlisted and plays only in kits that use it. rightsConfirmed: the user
    /// said they made the sound or may share it (the call refuses without). Errors: Api 413 over
    /// the quota or the size limit, 403 without a confirmed email, 422 not an audio file,
    /// "upload_failed", "upload_pending" (Error::body["upload_id"] for GetKitUpload).
    Result<KitUpload> UploadKitSound(const std::filesystem::path& file, bool rightsConfirmed,
                                     const std::atomic<bool>* cancel = nullptr, int timeoutSeconds = 120);
    /// The state of an upload: "awaiting_upload", "uploaded", "processing", "ready" or "failed".
    Result<KitUpload> GetKitUpload(const std::string& id);

    // --- low level -----------------------------------------------------------------------
    enum class Auth
    {
        None,     ///< anonymous
        Required, ///< Bearer token; NotSignedIn error without a session
        Optional, ///< Bearer token when signed in; anonymous when signed out or the token is refused
    };
    /// Any /v1 call. `path` starts with "/v1/". body: JSON for POST/PUT/PATCH (null = none).
    Result<nlohmann::json> Call(const std::string& method, const std::string& path,
                                const std::vector<std::pair<std::string, std::string>>& query,
                                const nlohmann::json& body, Auth auth, const std::string& idempotencyKey = {},
                                int* statusOut = nullptr);

    /// A valid access token (refreshed if it expires within a minute), for hosts that call the API
    /// themselves.
    Result<std::string> AccessToken(bool forceRefresh = false);

private:
    struct OAuthReply;
    Result<OAuthReply> OAuthPost(const std::string& path, const std::vector<std::pair<std::string, std::string>>& form);
    Result<void> StoreTokenReply(const nlohmann::json& j);
    Result<std::string> RefreshLocked(bool force);
    Headers BaseHeaders() const;
    int64_t Now() const;
    bool Sleep(int ms, const std::atomic<bool>* cancel) const;
    /// A generation's file through a .part file; `urlOf` picks its link, from the generation got
    /// again when the link has expired.
    Result<void> DownloadGenerationFile(const Generation& generation, const std::function<std::string(const Generation&)>& urlOf,
                                        const std::filesystem::path& file, const std::atomic<bool>* cancel);

    ClientConfig m_cfg;
    std::string m_apiBase, m_authBase, m_userAgent;
    std::mutex m_tokenMutex;
    std::optional<Tokens> m_tokens;
    bool m_tokensLoaded = false;
};

/// The terms page from a "terms_not_accepted" error, or empty.
std::string TermsUrl(const Error& error);

/// "https://api.sample.cloud/v1/" -> "https://api.sample.cloud"
std::string NormalizeApiBase(const std::string& apiBase);
/// "https://api.sample.cloud" -> "https://sample.cloud" (drops a leading "api." and any path)
std::string AuthBaseFor(const std::string& apiBase);

} // namespace samplecloud
