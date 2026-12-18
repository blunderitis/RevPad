// SHA-256 of the tested Plague Scheme editor-v1 packages.
#if defined(_M_ARM64)
constexpr auto assetName = "pscm-windows-arm64.tar.gz";
constexpr auto assetHash = "0e7febf19ecaefd865a737bb8199087f5f6cb591b55022a6cb3f338073a36150";
constexpr size_t assetBytes = 330723;
#elif defined(_M_IX86)
constexpr auto assetName = "pscm-windows-x86.tar.gz";
constexpr auto assetHash = "1a0044cd11780957b6c8f81e1d9d7ce2ef1ca4a6723224cdc6e7c645d8b9345e";
constexpr size_t assetBytes = 360047;
#elif defined(_WIN64)
constexpr auto assetName = "pscm-windows-x64.tar.gz";
constexpr auto assetHash = "6f1b36af9ca7abc553feb490a9592a97a2a6a7e6b89133d4c766aa0ee23afc86";
constexpr size_t assetBytes = 349933;
#elif defined(__APPLE__) && defined(__aarch64__)
constexpr auto assetName = "pscm-macos-arm64.tar.gz";
constexpr auto assetHash = "2240d1b0d6fc6ce62ed970f65ae358f166c8e4b84c16c3bffd862072d911cf18";
constexpr size_t assetBytes = 338414;
#elif defined(__linux__) && defined(__x86_64__)
constexpr auto assetName = "pscm-linux-x64.tar.gz";
constexpr auto assetHash = "c4f756e25210ac2bd35b25a08bc5375b70c5990a52946861f7f068f9ab96aec8";
constexpr size_t assetBytes = 393160;
#else
constexpr auto assetName = "";
constexpr auto assetHash = "";
constexpr size_t assetBytes = 0;
#endif
