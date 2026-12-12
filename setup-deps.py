import hashlib
import os
import sys
import platform
import tempfile
import urllib.request
import zipfile
import shutil

ORGANIZATION = "moonlight-stream"
PREBUILT_REPO = "moonlight-qt-deps"
TAG = "v15"
# SHA-256 from assets[].digest at
# https://api.github.com/repos/moonlight-stream/moonlight-qt-deps/releases/tags/v15
SHA256 = {
    "macOS-universal.zip": "224ca3403984fed623581218707fc6ce601d3a6d3ea2b3abe9b6ff21eec769fb",
    "steamlink.zip": "33c809e9a582a11c49f2dd2047a7f6ccf5e5145bd435dfac6d95776f47f2bc3f",
}

def get_platform_config():
    system = platform.system()
    if system == "Darwin":
        return "mac", "macOS-universal.zip"
    if system == "Linux":
        return "steamlink", "steamlink.zip"

    print(f"Error: Unsupported platform ({system})")
    sys.exit(1)

def download_and_extract():
    subfolder, asset_name = get_platform_config()
    expected = SHA256[asset_name]
    target_dir = os.path.join(os.getcwd(), "libs", subfolder)
    url = f"https://github.com/{ORGANIZATION}/{PREBUILT_REPO}/releases/download/{TAG}/{asset_name}"

    with tempfile.TemporaryDirectory() as work:
        archive_path = os.path.join(work, asset_name)
        print(f"Downloading {asset_name}...")
        try:
            urllib.request.urlretrieve(url, archive_path)
        except Exception as e:
            sys.exit(f"Download failed: {e}")

        with open(archive_path, "rb") as archive:
            digest = hashlib.sha256()
            for block in iter(lambda: archive.read(1024 * 1024), b""):
                digest.update(block)
            actual = digest.hexdigest()
            if actual != expected:
                sys.exit(f"SHA-256 mismatch for {asset_name}: expected {expected}, got {actual}")

            if os.path.exists(target_dir):
                print("Cleaning target directory...")
                shutil.rmtree(target_dir)

            print(f"Extracting {asset_name}...")
            with zipfile.ZipFile(archive) as zip_ref:
                zip_ref.extractall(target_dir)

    print("Dependencies successfully deployed")

if __name__ == "__main__":
    download_and_extract()
