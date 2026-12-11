# -*- coding: utf-8 -*-
"""DxLibのヘッダー／ライブラリを更新するスクリプト。

現行フォルダのバックアップを作ってから、指定URLのアーカイブを
ダウンロード・展開し、ヘッダーとライブラリを差し替える。
失敗した場合はバックアップフォルダから手動で戻せる。

使い方:
    python update_dxlib.py --url <アーカイブURL> [--repo <リポジトリ>] [--yes]
"""

import argparse
import shutil
import sys
import tempfile
import urllib.request
import zipfile
from datetime import datetime
from pathlib import Path

# DxLibのヘッダー／ライブラリが置かれているフォルダ。
TARGET_FOLDERS = ["プロジェクトに追加すべきファイル_VC用", "EffekseerForDXLib"]


def find_library_source(extracted):
    """展開した中から DxLib.h のあるフォルダを探す。"""
    candidates = [path.parent for path in extracted.rglob("DxLib.h")]
    if not candidates:
        return None
    # ライブラリも一緒に置かれているフォルダを優先する。
    for candidate in candidates:
        if any(candidate.glob("DxLib*.lib")):
            return candidate
    return candidates[0]


def main():
    parser = argparse.ArgumentParser(description="DxLibを更新します。")
    parser.add_argument("--url", required=True,
                        help="DxLibアーカイブ（zip）のURL")
    parser.add_argument("--repo", default=".",
                        help="リポジトリのルート")
    parser.add_argument("--yes", action="store_true",
                        help="確認なしで上書きする")
    args = parser.parse_args()
    repo = Path(args.repo).resolve()

    print("注意: EffekseerForDXLib は特定のDxLibバージョン向けに"
          "ビルドされている場合があります。DxLibだけを更新すると"
          "リンクエラーや描画不良が出ることがあるため、更新後は"
          "Visual Studioでリビルドして動作確認してください。")
    if not args.yes:
        answer = input("現行フォルダをバックアップして上書きしますか？ [y/N] ")
        if answer.strip().lower() != "y":
            print("中止しました。")
            return 1

    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    backup_root = repo / "tools" / "ThroallInTuner" / "backups" / stamp
    for folder_name in TARGET_FOLDERS:
        source = repo / folder_name
        if source.is_dir():
            destination = backup_root / folder_name
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copytree(source, destination)
            print(f"バックアップ: {destination}")
    print(f"戻す場合は {backup_root} の中身を元の場所へコピーしてください。")

    with tempfile.TemporaryDirectory() as temp_dir:
        archive_path = Path(temp_dir) / "dxlib.zip"
        print(f"ダウンロード中: {args.url}")
        try:
            urllib.request.urlretrieve(args.url, archive_path)
        except OSError as error:
            print(f"ダウンロードできませんでした: {error}")
            print("接続できない場合は、公式サイトから手動で取得して"
                  "ください。現行ファイルは変更していません。")
            return 1
        extracted = Path(temp_dir) / "extracted"
        try:
            with zipfile.ZipFile(archive_path) as archive:
                archive.extractall(extracted)
        except zipfile.BadZipFile as error:
            print(f"アーカイブを展開できませんでした: {error}")
            return 1
        library_source = find_library_source(extracted)
        if library_source is None:
            print("アーカイブ内に DxLib.h が見つかりませんでした。"
                  "現行ファイルは変更していません。")
            return 1
        print(f"更新元: {library_source}")
        copied = 0
        for folder_name in TARGET_FOLDERS:
            target = repo / folder_name
            if not target.is_dir():
                continue
            for item in library_source.iterdir():
                if item.is_file() and item.suffix.lower() in (
                        ".h", ".lib", ".dll"):
                    # Effekseer側のファイルは上書きしない。
                    if item.name.startswith("Effekseer"):
                        continue
                    shutil.copy2(item, target / item.name)
                    copied += 1
        print(f"{copied}件のヘッダー／ライブラリを差し替えました。")
    print("更新後はVisual Studioでソリューションをリビルドし、"
          "ゲームが起動するか確認してください。")
    print(f"問題があればバックアップ {backup_root} から戻せます。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
