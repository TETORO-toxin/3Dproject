"""GLB / glTF を ASCII FBX へ変換する単体スクリプト。

Blender が無い環境でも、エディタのモデル変換経路から
GLB -> FBX -> MV1 へ進めるようにするためのフォールバック。
標準ライブラリだけで動く。

対応範囲:
- ノード階層（移動・回転・拡大縮小）
- 三角形メッシュ（位置・法線・UV・頂点カラー）
- マテリアルのベースカラー / 発光色
- 埋め込み画像・外部画像テクスチャ（FBXと同じフォルダへ書き出す）
- スキンとアニメーションは扱わない（静的モデル向け）

使い方:
    python glb_to_fbx.py input.glb output.fbx
"""

import base64
import json
import math
import re
import struct
import sys
from pathlib import Path
from urllib.parse import unquote

COMPONENT_FORMATS = {
    5120: ("b", 1),
    5121: ("B", 1),
    5122: ("h", 2),
    5123: ("H", 2),
    5125: ("I", 4),
    5126: ("f", 4),
}
TYPE_COUNTS = {
    "SCALAR": 1,
    "VEC2": 2,
    "VEC3": 3,
    "VEC4": 4,
    "MAT4": 16,
}


def fail(message):
    print(f"GLB_ERROR {message}", flush=True)
    raise SystemExit(4)


class GltfDocument:
    def __init__(self, path):
        self.path = Path(path)
        self.binary = b""
        data = self.path.read_bytes()
        if data[:4] == b"glTF":
            if len(data) < 20:
                fail("GLBファイルが短すぎます")
            json_length = struct.unpack_from("<I", data, 12)[0]
            self.gltf = json.loads(data[20:20 + json_length])
            offset = 20 + json_length
            while offset + 8 <= len(data):
                chunk_length, chunk_type = struct.unpack_from(
                    "<I4s", data, offset)
                chunk = data[offset + 8:offset + 8 + chunk_length]
                if chunk_type == b"BIN\x00":
                    self.binary = chunk
                offset += 8 + chunk_length
        else:
            self.gltf = json.loads(data.decode("utf-8"))
        self.buffers = [self._load_buffer(buffer)
                        for buffer in self.gltf.get("buffers", [])]

    def _load_buffer(self, buffer):
        uri = buffer.get("uri")
        if not uri:
            return self.binary
        if uri.startswith("data:"):
            return base64.b64decode(uri.split(",", 1)[1])
        return (self.path.parent / unquote(uri)).read_bytes()

    def accessor(self, index):
        accessor = self.gltf["accessors"][index]
        view = self.gltf["bufferViews"][accessor["bufferView"]]
        fmt, size = COMPONENT_FORMATS[accessor["componentType"]]
        count = TYPE_COUNTS[accessor["type"]]
        stride = view.get("byteStride", size * count)
        start = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
        data = self.buffers[view.get("buffer", 0)]
        values = []
        for item in range(accessor["count"]):
            offset = start + item * stride
            values.append(struct.unpack_from(
                "<" + fmt * count, data, offset))
        if accessor.get("normalized"):
            maximum = float((1 << (size * 8 - 1)) - 1) \
                if fmt.islower() else float((1 << (size * 8)) - 1)
            values = [tuple(max(-1.0, value / maximum)
                            for value in item) for item in values]
        return values

    def image_bytes(self, image):
        uri = image.get("uri")
        if uri:
            if uri.startswith("data:"):
                return base64.b64decode(uri.split(",", 1)[1])
            return (self.path.parent / unquote(uri)).read_bytes()
        view = self.gltf["bufferViews"][image["bufferView"]]
        start = view.get("byteOffset", 0)
        data = self.buffers[view.get("buffer", 0)]
        return data[start:start + view["byteLength"]]


def safe_name(name, fallback):
    cleaned = re.sub(r"[^A-Za-z0-9_.-]+", "_", str(name or "")).strip("_")
    return cleaned or fallback


def numbers(values, digits=7):
    return ",".join(f"{value:.{digits}g}" for value in values)


def quaternion_to_euler_degrees(quaternion):
    x, y, z, w = quaternion
    # FBXの既定回転順 XYZ に合わせる。
    sinr = 2.0 * (w * x + y * z)
    cosr = 1.0 - 2.0 * (x * x + y * y)
    roll = math.atan2(sinr, cosr)
    sinp = max(-1.0, min(1.0, 2.0 * (w * y - z * x)))
    pitch = math.asin(sinp)
    siny = 2.0 * (w * z + x * y)
    cosy = 1.0 - 2.0 * (y * y + z * z)
    yaw = math.atan2(siny, cosy)
    return (math.degrees(roll), math.degrees(pitch), math.degrees(yaw))


class FbxWriter:
    def __init__(self, document, destination):
        self.doc = document
        self.gltf = document.gltf
        self.destination = Path(destination)
        self.next_id = 1000000
        self.objects = []
        self.connections = []
        self.material_ids = {}
        self.texture_files = {}

    def new_id(self):
        self.next_id += 1
        return self.next_id

    def connect(self, child, parent, prop=None):
        if prop:
            self.connections.append(
                f'\tC: "OP",{child},{parent},"{prop}"')
        else:
            self.connections.append(f'\tC: "OO",{child},{parent}')

    def write_texture(self, image_index):
        if image_index in self.texture_files:
            return self.texture_files[image_index]
        image = self.gltf["images"][image_index]
        mime = image.get("mimeType", "image/png")
        extension = ".jpg" if "jpeg" in mime else ".png"
        stem = safe_name(self.destination.stem, "model")
        name = safe_name(image.get("name"), f"texture_{image_index}")
        if "." not in name:
            name += extension
        filename = f"{stem}_{name}"
        path = self.destination.parent / filename
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(self.doc.image_bytes(image))
        self.texture_files[image_index] = filename
        print(f"GLB_TEXTURE_SAVED {path}", flush=True)
        return filename

    def material(self, index):
        if index in self.material_ids:
            return self.material_ids[index]
        materials = self.gltf.get("materials", [])
        source = materials[index] if index is not None and \
            index < len(materials) else {}
        pbr = source.get("pbrMetallicRoughness", {})
        base = pbr.get("baseColorFactor", [1.0, 1.0, 1.0, 1.0])
        emissive = source.get("emissiveFactor", [0.0, 0.0, 0.0])
        name = safe_name(source.get("name"), f"Material_{index}")
        material_id = self.new_id()
        self.material_ids[index] = material_id
        self.objects.append(f'''\tMaterial: {material_id}, "Material::{name}", "" {{
\t\tVersion: 102
\t\tShadingModel: "phong"
\t\tMultiLayer: 0
\t\tProperties70:  {{
\t\t\tP: "DiffuseColor", "Color", "", "A",{numbers(base[:3])}
\t\t\tP: "DiffuseFactor", "Number", "", "A",1
\t\t\tP: "EmissiveColor", "Color", "", "A",{numbers(emissive[:3])}
\t\t\tP: "EmissiveFactor", "Number", "", "A",1
\t\t\tP: "Opacity", "Number", "", "A",{base[3] if len(base) > 3 else 1}
\t\t\tP: "ShininessExponent", "Number", "", "A",20
\t\t}}
\t}}''')
        texture = pbr.get("baseColorTexture")
        if texture is not None:
            image_index = self.gltf["textures"][texture["index"]]["source"]
            filename = self.write_texture(image_index)
            texture_id = self.new_id()
            video_id = self.new_id()
            self.objects.append(f'''\tVideo: {video_id}, "Video::{filename}", "Clip" {{
\t\tType: "Clip"
\t\tProperties70:  {{
\t\t\tP: "Path", "KString", "XRefUrl", "", "{filename}"
\t\t}}
\t\tUseMipMap: 0
\t\tFilename: "{filename}"
\t\tRelativeFilename: "{filename}"
\t}}
\tTexture: {texture_id}, "Texture::{filename}", "" {{
\t\tType: "TextureVideoClip"
\t\tVersion: 202
\t\tTextureName: "Texture::{filename}"
\t\tProperties70:  {{
\t\t\tP: "CurrentTextureBlendMode", "enum", "", "",0
\t\t\tP: "UVSet", "KString", "", "", "map1"
\t\t\tP: "UseMaterial", "bool", "", "",1
\t\t}}
\t\tMedia: "Video::{filename}"
\t\tFileName: "{filename}"
\t\tRelativeFilename: "{filename}"
\t\tModelUVTranslation: 0,0
\t\tModelUVScaling: 1,1
\t\tTexture_Alpha_Source: "None"
\t\tCropping: 0,0,0,0
\t}}''')
            self.connect(video_id, texture_id)
            self.connect(texture_id, material_id, "DiffuseColor")
        return material_id

    def geometry(self, mesh_index, primitive, name):
        attributes = primitive["attributes"]
        positions = self.doc.accessor(attributes["POSITION"])
        if "indices" in primitive:
            indices = [item[0] for item in
                       self.doc.accessor(primitive["indices"])]
        else:
            indices = list(range(len(positions)))
        if primitive.get("mode", 4) != 4:
            fail("三角形以外のメッシュには対応していません")
        normals = self.doc.accessor(attributes["NORMAL"]) \
            if "NORMAL" in attributes else []
        uvs = self.doc.accessor(attributes["TEXCOORD_0"]) \
            if "TEXCOORD_0" in attributes else []
        colors = self.doc.accessor(attributes["COLOR_0"]) \
            if "COLOR_0" in attributes else []

        polygon_indices = []
        for start in range(0, len(indices) - 2, 3):
            a, b, c = indices[start:start + 3]
            polygon_indices.extend((a, b, -c - 1))

        layers = []
        if normals:
            layers.append(f'''\t\tLayerElementNormal: 0 {{
\t\t\tVersion: 101
\t\t\tName: ""
\t\t\tMappingInformationType: "ByVertice"
\t\t\tReferenceInformationType: "Direct"
\t\t\tNormals: *{len(normals) * 3} {{
\t\t\t\ta: {numbers(value for item in normals for value in item)}
\t\t\t}}
\t\t}}''')
        if uvs:
            # glTFは左上原点、FBXは左下原点のためVを反転する。
            flipped = [(u, 1.0 - v) for u, v in uvs]
            layers.append(f'''\t\tLayerElementUV: 0 {{
\t\t\tVersion: 101
\t\t\tName: "map1"
\t\t\tMappingInformationType: "ByVertice"
\t\t\tReferenceInformationType: "Direct"
\t\t\tUV: *{len(flipped) * 2} {{
\t\t\t\ta: {numbers(value for item in flipped for value in item)}
\t\t\t}}
\t\t}}''')
        if colors:
            rgba = [tuple(item) + ((1.0,) if len(item) == 3 else ())
                    for item in colors]
            layers.append(f'''\t\tLayerElementColor: 0 {{
\t\t\tVersion: 101
\t\t\tName: "colorSet1"
\t\t\tMappingInformationType: "ByVertice"
\t\t\tReferenceInformationType: "Direct"
\t\t\tColors: *{len(rgba) * 4} {{
\t\t\t\ta: {numbers(value for item in rgba for value in item)}
\t\t\t}}
\t\t}}''')
        layers.append('''\t\tLayerElementMaterial: 0 {
\t\t\tVersion: 101
\t\t\tName: ""
\t\t\tMappingInformationType: "AllSame"
\t\t\tReferenceInformationType: "IndexToDirect"
\t\t\tMaterials: *1 {
\t\t\t\ta: 0
\t\t\t}
\t\t}''')
        layer_entries = []
        if normals:
            layer_entries.append(
                '\t\t\tLayerElement:  {\n'
                '\t\t\t\tType: "LayerElementNormal"\n'
                '\t\t\t\tTypedIndex: 0\n\t\t\t}')
        if uvs:
            layer_entries.append(
                '\t\t\tLayerElement:  {\n'
                '\t\t\t\tType: "LayerElementUV"\n'
                '\t\t\t\tTypedIndex: 0\n\t\t\t}')
        if colors:
            layer_entries.append(
                '\t\t\tLayerElement:  {\n'
                '\t\t\t\tType: "LayerElementColor"\n'
                '\t\t\t\tTypedIndex: 0\n\t\t\t}')
        layer_entries.append(
            '\t\t\tLayerElement:  {\n'
            '\t\t\t\tType: "LayerElementMaterial"\n'
            '\t\t\t\tTypedIndex: 0\n\t\t\t}')

        geometry_id = self.new_id()
        self.objects.append(f'''\tGeometry: {geometry_id}, "Geometry::{name}", "Mesh" {{
\t\tProperties70:  {{
\t\t\tP: "Color", "ColorRGB", "Color", "",0.8,0.8,0.8
\t\t}}
\t\tVertices: *{len(positions) * 3} {{
\t\t\ta: {numbers(value for item in positions for value in item)}
\t\t}}
\t\tPolygonVertexIndex: *{len(polygon_indices)} {{
\t\t\ta: {numbers(polygon_indices)}
\t\t}}
\t\tGeometryVersion: 124
{chr(10).join(layers)}
\t\tLayer: 0 {{
\t\t\tVersion: 100
{chr(10).join(layer_entries)}
\t\t}}
\t}}''')
        return geometry_id

    def model(self, name, translation, rotation, scale):
        model_id = self.new_id()
        self.objects.append(f'''\tModel: {model_id}, "Model::{name}", "Mesh" {{
\t\tVersion: 232
\t\tProperties70:  {{
\t\t\tP: "InheritType", "enum", "", "",1
\t\t\tP: "ScalingMax", "Vector3D", "Vector", "",0,0,0
\t\t\tP: "DefaultAttributeIndex", "int", "Integer", "",0
\t\t\tP: "Lcl Translation", "Lcl Translation", "", "A",{numbers(translation)}
\t\t\tP: "Lcl Rotation", "Lcl Rotation", "", "A",{numbers(rotation)}
\t\t\tP: "Lcl Scaling", "Lcl Scaling", "", "A",{numbers(scale)}
\t\t}}
\t\tShading: T
\t\tCulling: "CullingOff"
\t}}''')
        return model_id

    def add_node(self, node_index, parent_id):
        node = self.gltf["nodes"][node_index]
        name = safe_name(node.get("name"), f"Node_{node_index}")
        if "matrix" in node:
            fail("行列形式のノード変換には対応していません")
        translation = node.get("translation", [0.0, 0.0, 0.0])
        rotation = quaternion_to_euler_degrees(
            node.get("rotation", [0.0, 0.0, 0.0, 1.0]))
        scale = node.get("scale", [1.0, 1.0, 1.0])
        model_id = self.model(name, translation, rotation, scale)
        self.connect(model_id, parent_id)
        if "mesh" in node:
            mesh = self.gltf["meshes"][node["mesh"]]
            primitives = mesh.get("primitives", [])
            for primitive_index, primitive in enumerate(primitives):
                part_name = name if len(primitives) == 1 else \
                    f"{name}_{primitive_index}"
                if len(primitives) == 1:
                    part_id = model_id
                else:
                    part_id = self.model(
                        part_name, [0, 0, 0], [0, 0, 0], [1, 1, 1])
                    self.connect(part_id, model_id)
                geometry_id = self.geometry(
                    node["mesh"], primitive, part_name)
                self.connect(geometry_id, part_id)
                material_id = self.material(primitive.get("material"))
                self.connect(material_id, part_id)
        for child in node.get("children", []):
            self.add_node(child, model_id)
        return model_id

    def write(self):
        scenes = self.gltf.get("scenes", [])
        scene_index = self.gltf.get("scene", 0)
        roots = scenes[scene_index].get("nodes", []) if scenes else \
            list(range(len(self.gltf.get("nodes", []))))
        for root in roots:
            self.add_node(root, 0)
        copyright_text = (self.gltf.get("asset", {}) or {}).get(
            "copyright", "").replace('"', "'")
        document = f'''; FBX 7.4.0 project file
; Converted from glTF. {copyright_text}

FBXHeaderExtension:  {{
\tFBXHeaderVersion: 1003
\tFBXVersion: 7400
\tCreator: "glb_to_fbx"
\tSceneInfo: "SceneInfo::GlobalInfo", "UserData" {{
\t\tType: "UserData"
\t\tVersion: 100
\t\tMetaData:  {{
\t\t\tVersion: 100
\t\t\tTitle: ""
\t\t\tSubject: ""
\t\t\tAuthor: ""
\t\t\tKeywords: ""
\t\t\tRevision: ""
\t\t\tComment: "{copyright_text}"
\t\t}}
\t\tProperties70:  {{
\t\t\tP: "DocumentUrl", "KString", "Url", "", "{self.destination.name}"
\t\t\tP: "SrcDocumentUrl", "KString", "Url", "", "{self.doc.path.name}"
\t\t}}
\t}}
}}
GlobalSettings:  {{
\tVersion: 1000
\tProperties70:  {{
\t\tP: "UpAxis", "int", "Integer", "",1
\t\tP: "UpAxisSign", "int", "Integer", "",1
\t\tP: "FrontAxis", "int", "Integer", "",2
\t\tP: "FrontAxisSign", "int", "Integer", "",1
\t\tP: "CoordAxis", "int", "Integer", "",0
\t\tP: "CoordAxisSign", "int", "Integer", "",1
\t\tP: "OriginalUpAxis", "int", "Integer", "",1
\t\tP: "OriginalUpAxisSign", "int", "Integer", "",1
\t\tP: "UnitScaleFactor", "double", "Number", "",100
\t\tP: "OriginalUnitScaleFactor", "double", "Number", "",100
\t}}
}}
Documents:  {{
\tCount: 1
\tDocument: 123456789, "", "Scene" {{
\t\tProperties70:  {{
\t\t\tP: "SourceObject", "object", "", ""
\t\t\tP: "ActiveAnimStackName", "KString", "", "", ""
\t\t}}
\t\tRootNode: 0
\t}}
}}
References:  {{
}}
Definitions:  {{
\tVersion: 100
\tCount: {len(self.objects)}
}}
Objects:  {{
{chr(10).join(self.objects)}
}}
Connections:  {{
{chr(10).join(self.connections)}
}}
'''
        self.destination.parent.mkdir(parents=True, exist_ok=True)
        self.destination.write_text(document, encoding="utf-8")
        print(f"GLB_FBX_OK {self.destination} "
              f"{self.destination.stat().st_size}", flush=True)
        print(f"GLB_TEXTURES {len(self.texture_files)}", flush=True)


def main(argv):
    if len(argv) != 3:
        print("usage: glb_to_fbx.py input.glb output.fbx",
              file=sys.stderr)
        return 2
    try:
        document = GltfDocument(argv[1])
        FbxWriter(document, argv[2]).write()
    except SystemExit:
        raise
    except Exception as error:  # noqa: BLE001
        fail(repr(error))
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
