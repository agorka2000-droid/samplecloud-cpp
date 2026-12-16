# samplecloud-cpp

C++ client library for the [sample.cloud](https://sample.cloud) API: sign-in, catalog search, the
user's library, getting packs and sounds, and downloading them into a local library folder. It is
what [SampleCloud Player](https://github.com/agorka2000-droid/samplecloud-player) uses, and it is
meant for any desktop app or plugin that wants sample.cloud content.

- C++17, CMake, static library `samplecloud::samplecloud`.
- Windows: WinHTTP and Windows Credential Manager. macOS: libcurl and the Keychain. Linux: libcurl and
  a 0600 credentials file.
- One dependency besides the OS: [nlohmann/json](https://github.com/nlohmann/json), found or fetched.
- No exceptions: every call returns `Result<T>` (a value or an `Error` with kind, HTTP status,
  machine-readable code and request id).
- Blocking calls, safe from several threads. Run them on a worker thread, never on an audio thread.

## Status

0.1: everything a sampler needs for milestone 2 of SampleCloud Player. The API is young and
may still change.

| Area | Calls |
|---|---|
| Sign-in | OAuth device flow (RFC 8628): `StartDeviceAuthorization`, `PollDeviceAuthorization`, `WaitForDeviceAuthorization`. Refresh-token rotation, refresh one minute before expiry and after a 401. Tokens shared by all instances and processes through the token store. `SignInWithToken` for personal access tokens. `SignOut` revokes the session. |
| Catalog (no sign-in: requests carry the app's `Client-Id`) | `SearchAssets` (text, kind, pack, instruments, genres, moods, attributes, tags, BPM, key, sort, cursor paging, facet counts), `GetAsset`, `ListPacks`, `GetPack`, `GetTaxonomy` (filter terms) |
| Account and library | `Me`, `Library` (paged), `Acquire` (with the terms-acceptance step), `CreateDownload` |
| Downloads | `Download`: 4 parallel files, `.part` files and rename, size and sha256 checks, files already present are skipped, fresh links when they expire, retries, progress, cancel. `Install`: the same into the shared library folder. |
| Generation | `GenerationModels` (with a purpose hint such as `"sfz-player"`), `CreateGeneration`, `GetGeneration` (poll), `ListGenerations` (with the daily limits), `DeleteGeneration`, `DownloadGenerationAudio` (fresh link when it expired); loop models take `bars` at a `bpm`; a finished generation's `privateAssetId` is an unlisted sound of the user that kits and packs use as it is. Each model's `params` is the schema of every input it takes (text, number, choice with preview clips, toggle, key): draw the form from it, and send inputs the fixed fields don't cover, such as the Voice model's `voice`, `delivery` and `language`, in `GenerationRequest::extra`. Needs the `generate` scope. |
| My packs | Packs of the user's own sounds (generations, kit uploads, presets) on `/v1/me/packs`: `ListMyPacks`, `CreateMyPack` (private, unlisted or public), `DeleteMyPack`, `AddToMyPack`, `AddGenerationToMyPack`. |
| Favorites and votes | `ListFavoriteIds`, `SetFavorite` (`/v1/me/favorites`: saved for oneself); `ListRatings`, `SetVote` (`/v1/me/ratings`: a public like or dislike, the private stars kept). |
| Kits | The pads instrument's kits (`kits.h`) on `/v1/kits`: `ListKits` (the user's or public ones), `GetKit` (pads as the site's KitData JSON, with the sounds it uses and their lossless web copies), `CreateKit`, `UpdateKit`, `DeleteKit`, `KitPageUrl`, and `UploadKitSound` / `GetKitUpload` for the user's own sounds on pads (needs a confirmed email; the user confirms the rights). |
| Safety | Manifest paths are checked and cleaned (`LocalRelPath`, `SafeJoin`); nothing is written outside the target folder. |
| Low level | `Call` for any other `/v1` endpoint, `AccessToken`, a pluggable `HttpTransport` and `TokenStore` |

## Use

```cmake
include(FetchContent)
FetchContent_Declare(samplecloud
    GIT_REPOSITORY https://github.com/agorka2000-droid/samplecloud-cpp.git
    GIT_TAG main)
FetchContent_MakeAvailable(samplecloud)
target_link_libraries(my_app PRIVATE samplecloud::samplecloud)
```

```cpp
#include <samplecloud/samplecloud.h>
using namespace samplecloud;

ClientConfig cfg;
cfg.clientId = "app_...";                         // your public OAuth client
cfg.userAgent = "MyApp/1.0";
cfg.tokenStore = MakeDefaultTokenStore("My App");  // OS credential store
Client client(cfg);

if (!client.IsSignedIn()) {
    auto da = client.StartDeviceAuthorization();
    // show da->userCode, open da->verificationUriComplete in the browser
    if (auto r = client.WaitForDeviceAuthorization(*da, &cancelFlag); !r) { /* r.error() */ }
}

AssetQuery q;
q.q = "felt piano";
q.kind = "program";
auto page = client.SearchAssets(q);

auto got = client.Acquire(Target::Asset(page->items[0].id));
if (!got && got.error().Is("terms_not_accepted")) {
    // show TermsUrl(got.error()); after the user agrees:
    got = client.Acquire(Target::Asset(page->items[0].id), /*acceptTerms*/ true);
}

LocalLibrary library(LocalLibrary::DefaultRoot(), client.ApiBase());
auto installed = client.Install(Target::Asset(page->items[0].id), library, {});
std::filesystem::path sfz = installed->MainFile();  // the program's .sfz
```

To sign in, an app needs its own OAuth client id: a public client (no secret) with the device-code
and refresh-token grants, registered by the sample.cloud team.

## Local library folder

`Install` writes to a folder that the sample.cloud command-line client can share. The layout is the
same as the CLI's `sync`:

```
<root>/<Pack Title>/...              a pack, files at their manifest paths
<root>/Sounds/<Pack Title>/...       single sounds, grouped by pack
<root>/.samplecloud/state.json       what is where (format version 1)
<root>/.samplecloud/lock             held while a process changes the folder
```

The default root is `%LOCALAPPDATA%\sample.cloud\Library`,
`~/Library/Application Support/sample.cloud/Library` or `$XDG_DATA_HOME/sample.cloud/Library`.

## Build and test

```sh
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Linux needs `libcurl4-openssl-dev` (or another libcurl development package). The unit tests run
against recorded server responses: device flow, refresh, 401 retry, rate limits, error parsing,
catalog and library parsing, acquisitions with terms, downloads (checksums, expired links, unsafe
paths), the library state file, paths and SHA-256.

`samplecloud-demo` tries the library from the command line:

```sh
samplecloud-demo search piano --kind program
samplecloud-demo --client-id app_... login
samplecloud-demo library
samplecloud-demo install pck_... --root ./Library
```

## Other languages

This repository is C++ only. SDKs for other languages are planned as separate packages generated
from the API's OpenAPI description (`GET https://api.sample.cloud/v1/openapi.json`).

## License

MIT, see `LICENSE`. nlohmann/json is MIT. "sample.cloud" and its logo are not covered by the
license.
