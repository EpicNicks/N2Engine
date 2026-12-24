#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include <filesystem>
#include <vector>

#include <math/UUID.hpp>
#include "engine/base/Asset.hpp"
#include "engine/common/UUIDHash.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/AssetMetadata.hpp"

namespace N2Engine::IO
{
    class ResourceLoader
    {
    public:
        using LoaderFunc = std::function<std::shared_ptr<Base::Asset>(const std::filesystem::path&)>;
        
        static ResourceLoader& Instance()
        {
            static ResourceLoader instance;
            return instance;
        }
        
        // === Initialization ===

        /// What a rescan found changed since the scan before it, each list sorted
        struct RescanResult
        {
            /// Files with no metadata before (new, or of an extension registered since)
            std::vector<ResourcePath> added;
            /// Files that were indexed and are gone: their metadata and cache entries are dropped (their .meta
            /// files are kept, so import settings come back with the file)
            std::vector<ResourcePath> removed;
            /// Files whose size or modification time changed
            std::vector<ResourcePath> modified;

            [[nodiscard]] bool Empty() const { return added.empty() && removed.empty() && modified.empty(); }
        };

        /**
         * Makes projectRoot the project: res:// is <projectRoot>/assets, .meta files go in <projectRoot>/.import,
         * and user:// is userDataRoot (created if missing). An empty userDataRoot is the shared folder every project
         * used before projects had ids (ProjectFile::UserDataBase()); a project's own is ProjectFile::UserDataPath().
         * Forgets everything about the previous project, then scans the assets.
         */
        void Initialize(const std::filesystem::path& projectRoot, const std::filesystem::path& userDataRoot = {});

        /**
         * A read-only loader never writes the project: it keeps what it finds in memory but writes no .meta file (new,
         * re-typed or sub-asset index), no .n2/asset-state.json and doesn't create the .import folder, and
         * SetImportSettings answers an error. For a process that shares the project folder with another that owns it
         * (the editor's play host, whose edit host does the indexing). Call it before Initialize; Initialize doesn't
         * change it. user:// is the game's own and is still created. Off by default.
         */
        void SetReadOnly(bool readOnly) { _readOnly = readOnly; }
        /// Read-only as asked (SetReadOnly), or because the project is a pack (IsPacked), which is never written
        [[nodiscard]] bool IsReadOnly() const { return _readOnly || _packed; }
        /**
         * Whether the project Initialize opened is a pack mounted in the virtual filesystem (Vfs; docs/packs.html) rather
         * than a folder on disk: its files are read from the pack, listed from the pack's directory, and nothing is
         * written (no .meta, no .n2/asset-state.json). user:// is still the game's own folder on disk.
         */
        [[nodiscard]] bool IsPacked() const { return _packed; }
        /// Indexes new and changed files under the assets folder and forgets deleted ones; returns what changed
        RescanResult RescanAssets();

        /// What RefreshAsset found out about one file
        enum class RefreshResult
        {
            Missing,   ///< no such file, or not one the loader has a loader for (nothing changed)
            Added,     ///< no metadata before
            Modified,  ///< its size or modification time changed
            Unchanged
        };
        /**
         * RescanAssets for one project file (a res:// path): brings its metadata up to date, indexing it if it is
         * new. What a caller that has just written the file does, without scanning the whole folder. The cached copy
         * of a changed file is kept (Reload drops it). A path that isn't a res:// file with a loader, or a file that is gone
         * (a rescan forgets it), is Missing.
         */
        RefreshResult RefreshAsset(const ResourcePath &resourcePath);

        /**
         * Whether the files a scan looks at differ from the last scan's (a file added, removed, or with another size
         * or modification time), by walking the assets folder and reading only what the directory listing holds: no
         * file is opened, so it is cheap enough to ask every second. The editor's watcher asks, and calls
         * RescanAssets when it says yes. The comparison is a fingerprint taken before each scan reads anything, so a
         * file changed during a scan counts as changed afterwards. False before Initialize.
         */
        [[nodiscard]] bool AssetsChangedOnDisk() const;

        /// Where the last-seen size and modification time of every asset are kept (<project>/.n2/asset-state.json)
        [[nodiscard]] std::filesystem::path GetAssetStatePath() const;
        
        // === Loading ===
        template <typename T = Base::Asset>
        std::shared_ptr<T> Load(const IO::ResourcePath& resourcePath);
        
        template <typename T = Base::Asset>
        std::shared_ptr<T> LoadByUUID(const Math::UUID& uuid);
        
        template <typename T = Base::Asset>
        std::shared_ptr<T> GetCached(const IO::ResourcePath& resourcePath) const;
        
        /// A loaded asset by its .meta UUID, without loading anything
        template <typename T = Base::Asset>
        std::shared_ptr<T> GetCachedByUUID(const Math::UUID& uuid) const;
        
        // === Metadata ===
        const AssetMetadata* GetMetadata(const ResourcePath& resourcePath) const;
        const AssetMetadata* GetMetadata(const Math::UUID& uuid) const;
        Math::UUID GetUUID(const IO::ResourcePath& resourcePath) const;
        /// GetUUID, or for a file not indexed (yet) the UUID a scan would mint for it: the hash of its path, or "path#2",
        /// ... when an asset moved away from that path still holds it. ZERO only when ResourceUUID isn't initialised.
        [[nodiscard]] Math::UUID GetOrMintUUID(const IO::ResourcePath& resourcePath) const;

        // === Path Conversion ===
        std::filesystem::path Resolve(const ResourcePath& resourcePath) const;
        IO::ResourcePath MakeResourcePath(const std::filesystem::path& physicalPath) const;
        
        // === Registration ===
        /// A new extension registered after Initialize rescans the assets, so its files get metadata
        void RegisterLoader(const std::string& extension, LoaderFunc loader);
        
        template <typename T>
        void RegisterSimpleLoader(const std::string& extension);
        
        template <typename T>
        void RegisterAsset(std::shared_ptr<T> asset, const ResourcePath& path);
        
        // === Import settings ===

        /**
         * Replaces an asset's import settings (the .meta's customData) with customData, which must be a JSON object
         * (null means empty), and saves the .meta. The index of a file's sub-assets (customData.subAssets and
         * subAssetsSource) belongs to the loader: it is kept as it is, and those two keys in customData are ignored.
         * The cached copy of the asset is not touched (it was made with the old settings); Reload it. An error
         * message when the path isn't an indexed project file, customData isn't an object, or the .meta can't be saved.
         */
        [[nodiscard]] std::expected<void, std::string> SetImportSettings(const ResourcePath &resourcePath,
                                                                         const nlohmann::json &customData);

        // === Moving ===

        /// One asset a move carried: the UUID is the same before and after
        struct MovedAsset
        {
            ResourcePath from;
            ResourcePath to;
            Math::UUID uuid;
            std::string type;
        };

        /// The indexed assets at `prefix` (a file) or under it (a folder), sorted by path
        [[nodiscard]] std::vector<ResourcePath> AssetsUnder(const ResourcePath &prefix) const;

        /**
         * Moves the project file or folder `from` to `to` (res:// paths, `to` the new full path) keeping every indexed
         * asset's UUID. In order: writes each asset's new .meta (new resourcePath, the same uuid, customData kept, and for
         * a file with sub-assets uuidSeed, so a model's parts keep their UUIDs), calls `renameOnDisk` (which renames the
         * file or folder: the caller owns the file operation), then re-keys the index, the caches, the sub-asset map and
         * the asset state, and removes the old .meta files (a folder's other .meta files, of files the scan does not
         * index, follow their files). When `renameOnDisk` fails, the .meta files are put back and nothing has changed.
         * A case-only rename (`from` and `to` the same file on a case-insensitive file system) renames the .meta too. Error
         * text, with nothing changed, for a read-only loader, a path that is not res://, an indexed asset already at a
         * destination, a .meta that cannot be written, or the rename's own error. A folder holding no asset is fine.
         * Returns the assets moved, in path order. Moving back (`to`, `from`) undoes a move.
         */
        [[nodiscard]] std::expected<std::vector<MovedAsset>, std::string> MovePath(
            const ResourcePath &from, const ResourcePath &to,
            const std::function<std::expected<void, std::string>()> &renameOnDisk);

        // === Sub-assets (a model's meshes, materials and textures) ===

        /// One entry of a file's sub-asset index
        struct SubAssetIndexEntry
        {
            std::string key;  ///< "mesh/Body"
            std::string type; ///< its resource type, "Mesh"
            Math::UUID uuid;  ///< ResourceUUID::FromSubAsset(seed, key): seed is the parent's .meta uuidSeed, else its path
        };

        /// Where a sub-asset UUID points: the file holding it and its key there
        struct SubAssetLocation
        {
            ResourcePath parent;
            std::string key;
        };

        /**
         * Records a project file's sub-assets: maps each entry's UUID to (parent, key), so LoadByUUID can load the
         * parent and return the child, and writes the index into the parent's .meta as customData.subAssets
         * ({"mesh/Body": {"type": "Mesh", "uuid": "..."}, ...}) when it changed, keeping the rest of customData. The
         * entries replace any recorded for this parent before. Load calls it when a file with sub-assets first loads
         * (the scan only reads indexes back, it never parses a model). False, doing nothing, for a path that isn't a
         * scanned project file.
         */
        bool SetSubAssetIndex(const ResourcePath& parent, const std::vector<SubAssetIndexEntry>& entries);
        /// A file's recorded sub-assets (its .meta index, when it describes the file as it is now), sorted by key,
        /// with their UUIDs: empty for a file without sub-assets, one never loaded, or a path that isn't indexed
        [[nodiscard]] std::vector<SubAssetIndexEntry> GetSubAssets(const ResourcePath &parent) const;
        /// The parent and key a sub-asset UUID names, or nullptr for a UUID that isn't a known sub-asset
        [[nodiscard]] const SubAssetLocation* FindSubAssetLocation(const Math::UUID& uuid) const;
        /// A resource type whose files have sub-assets ("Model"). LoadByUUID of an unknown UUID loads every such file
        /// that has no sub-asset index yet (a project whose .import folder is new), once, then looks again.
        void RegisterSubAssetParentType(const std::string& resourceType);

        // === Cache Management ===
        void ClearCache();
        void RemoveUnused();
        /// Drops one asset from the cache, so its memory goes with its last user (at once when nothing uses it). The next
        /// Load reads the file again. False when it was not cached.
        bool Release(const ResourcePath& resourcePath);
        
        // === Hot Reload ===
        bool HasSourceChanged(const ResourcePath& resourcePath) const;
        bool Reload(const ResourcePath& resourcePath);
        
        // === Query ===
        bool Exists(const ResourcePath& resourcePath) const;
        std::vector<AssetMetadata> GetAllAssets() const;
        std::vector<AssetMetadata> GetAssetsByType(const std::string& type) const;
        
        std::filesystem::path GetProjectRoot() const { return _projectRoot; }
        std::filesystem::path GetAssetsRoot() const { return _assetsRoot; }
        /// The folder of the project's generated data (.import/): the cooked shaders of the user shaders are under shaders/<uuid>/
        std::filesystem::path GetMetadataRoot() const { return _metadataRoot; }
        /// Where user:// paths resolve (see Initialize); empty before Initialize
        std::filesystem::path GetUserDataRoot() const { return _userDataRoot; }
        
    private:
        ResourceLoader() = default;
        
        /// Indexes every file with a loader under directory, recording in result what is new or changed, and in
        /// seen every such file found (even one whose metadata failed), so RescanAssets can tell what is gone
        void ScanDirectory(const std::filesystem::path& directory, RescanResult& result,
                           std::unordered_set<ResourcePath, ResourcePath::Hash>& seen);
        /// One file of a scan (a folder's walk or a pack's listing): indexed when a loader takes its extension
        void ScanOne(const std::filesystem::path& sourcePath, RescanResult& result,
                     std::unordered_set<ResourcePath, ResourcePath::Hash>& seen);
        AssetMetadata CreateOrUpdateMetadata(const std::filesystem::path& sourcePath);
        std::filesystem::path GetMetadataPath(const std::filesystem::path& sourcePath) const;
        /// path relative to the assets folder: the filesystem's relative() for a folder, lexical for a packed project
        [[nodiscard]] std::filesystem::path AssetsRelative(const std::filesystem::path& path) const;
        /// <project>/.import/<path>.meta for a res:// path, worked out lexically (the file need not exist)
        [[nodiscard]] std::filesystem::path MetaPathOf(const ResourcePath &resourcePath) const;
        /// Puts one file's fresh metadata in the index (RefreshAsset, Reload): when another indexed file already holds its
        /// UUID, that one keeps it and this one gets a new UUID, with a warning
        void IndexOne(const AssetMetadata &meta);
        /// The files with a loader under the assets folder, as a fingerprint of (path, size, modification time): the
        /// sum of one hash per file, so the walk's order doesn't matter, and the file count
        struct DirectoryFingerprint
        {
            std::uint64_t sum = 0;
            std::uint64_t count = 0;
            bool operator==(const DirectoryFingerprint &) const = default;
        };
        [[nodiscard]] DirectoryFingerprint ComputeFingerprint() const;
        /// Reads .n2/asset-state.json into _assetState (a missing or unreadable file is no state)
        void LoadAssetState();
        /// Writes .n2/asset-state.json when _assetStateDirty
        void SaveAssetState();
        /// The path a file's sub-asset UUIDs are hashed from: its .meta uuidSeed, else its own path
        [[nodiscard]] static ResourcePath SubAssetSeed(const AssetMetadata &meta);
        /// Whether `uuid` is held by an indexed asset other than `self`
        [[nodiscard]] bool UuidHeldByOther(const Math::UUID &uuid, const ResourcePath &self) const;
        /// A UUID for a file with none: FromPath(path), or the first variant of it no other asset holds
        [[nodiscard]] Math::UUID MintUuid(const ResourcePath &path) const;
        /// After a scan: when two indexed files hold one UUID, one keeps it (the one that held it before the scan, else
        /// one whose .meta stored it rather than one this scan minted it for, else the smallest path, compared with ASCII
        /// letters folded) and the others get new ones, with a warning. Then rebuilds the UUID map from the index.
        void ResolveDuplicateUuids(const std::unordered_map<Math::UUID, ResourcePath, UUIDHash> &heldBefore);
        /// Gives `path` a new UUID (MintUuid; its .meta rewritten, uuidSeed dropped, its cached copy and sub-asset entries
        /// dropped), because `keeper` holds the one it had
        void RegenerateUuid(const ResourcePath &path, const ResourcePath &keeper);
        /// Gives a just-loaded asset's sub-assets their UUIDs and resource path, and records the index
        void RegisterSubAssets(const ResourcePath& parent, const Base::Asset& asset);
        /// Whether a .meta's sub-asset index was written for the file as it is now (its customData.subAssetsSource
        /// size and time match the metadata's)
        static bool HasCurrentSubAssetIndex(const AssetMetadata& meta);
        /// Reads a scanned file's .meta sub-asset index into _subAssets (UUIDs re-derived from the seed and key); a
        /// stale index (the file changed) drops the old entries and the cached parent instead
        void ReadSubAssetIndex(const AssetMetadata& meta);
        /// The sub-asset a UUID names, loading its parent; nullptr if it isn't one
        std::shared_ptr<Base::Asset> LoadSubAsset(const Math::UUID& uuid);
        /// Loads every sub-asset parent file not yet indexed (and not tried before); whether any loaded
        bool LoadUnindexedSubAssetParents();

        std::filesystem::path _projectRoot;
        std::filesystem::path _assetsRoot;
        std::filesystem::path _metadataRoot;
        std::filesystem::path _userDataRoot;
        
        /// What each scanned file's size and modification time were when last seen, kept in .n2/asset-state.json (not in
        /// the .meta files, which would change with every edit of a file and are committed)
        struct AssetState
        {
            std::uint64_t lastModified = 0;
            std::size_t fileSize = 0;
        };
        std::unordered_map<ResourcePath, AssetState, ResourcePath::Hash> _assetState;
        bool _assetStateDirty = false;
        bool _assetStateWarned = false;
        DirectoryFingerprint _fingerprint;
        bool _hasFingerprint = false;
        bool _readOnly = false;
        /// The project root is inside a Vfs mount (set by Initialize)
        bool _packed = false;
        /// meta.SaveToFile(path), or true without writing when read-only
        bool PersistMeta(const AssetMetadata &meta, const std::filesystem::path &path) const;

        std::unordered_map<ResourcePath, AssetMetadata, ResourcePath::Hash> _metadata;
        /// Files that got their UUID by this scan (no .meta before): they lose a UUID clash with an older asset
        std::unordered_set<ResourcePath, ResourcePath::Hash> _mintedThisScan;
        std::unordered_map<Math::UUID, ResourcePath, UUIDHash> _uuidToPath;
        
        std::unordered_map<ResourcePath, std::shared_ptr<Base::Asset>, ResourcePath::Hash> _cache;
        std::unordered_map<Math::UUID, std::shared_ptr<Base::Asset>, UUIDHash> _cacheByUUID;
        
        std::unordered_map<std::string, LoaderFunc> _loaders;

        std::unordered_map<Math::UUID, SubAssetLocation, UUIDHash> _subAssets;
        std::unordered_set<std::string> _subAssetParentTypes;
        std::unordered_set<ResourcePath, ResourcePath::Hash> _subAssetParentsTried;
    };
}

// Template implementations
#include "engine/io/ResourceLoader.inl"