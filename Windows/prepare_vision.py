"""Prepare the offline visual index. Only the image encoders and label vectors ship."""
import json
from pathlib import Path
from prepare_analysis import build, fetch

folder = build / "windows/vision"
clip = "https://huggingface.co/Xenova/clip-vit-base-patch32/resolve/6b7c523703ae26e39be4b03774966f8571c7f523/"
yunet = "https://huggingface.co/opencv/face_detection_yunet/resolve/3cc26e7f1014a5ee5d74a42acee58bafc9d0a310/"

# First field is the English visual concept. The remaining fields are search aliases.
tags = """
a person|people 人物 人像 一个人
a group of people|people 人群 合照 多人
a smiling portrait|people 人像 笑脸
a child|people 儿童 孩子
a wedding|people 婚礼
a concert|stage 舞台 演出 音乐会
a city skyline|city 城市 天际线 建筑
a city street|city 街道 城市
a building|architecture 建筑 房子
an indoor room|interior 室内 房间
a temple|寺庙 建筑
a bridge|桥 大桥
a busy market|market 市场
a mountain range|mountains landscape 山 山脉 风景
green hills|landscape 山丘 风景
a tropical rainforest|trees forest jungle 热带雨林 树林 森林
a forest|trees woods 树木 森林 树林
tree branches and leaves|trees foliage 树叶 树枝 植物
a flower|flowers plant 花朵 植物
grassland|landscape grass 草原 草地
a waterfall|water 瀑布 水
a river|water 河流 水
a lake|water 湖泊 水
a sandy beach|sea ocean 海滩 沙滩 海边 大海
the ocean|sea water 海洋 大海 水
underwater coral|sea reef 水下 珊瑚
a blue sky with clouds|sky 蓝天 白云 天空
a sunset|sunrise 日落 晚霞 日出
a night landscape|night 夜景 夜晚 夜空
city lights at night|city night 城市 夜景 灯光
a snowy landscape|winter 雪景 冬天
a rainy day|rain 雨天 下雨
a winding road|road 公路 道路
a car|cars vehicle 汽车 车辆
a view through a windshield|driving car road 行车 汽车 公路
a train|火车
a boat|ship 船
an airplane|plane 飞机
a bicycle|bike 自行车
a dog|animal dogs 狗 动物
a cat|animal cats 猫 动物
a bird|animal birds 鸟 动物
a monkey|wildlife animal 猴子 动物
an orangutan|ape wildlife animal 猩猩 动物
a leopard|wildlife animal big cat 豹 野生动物
an elephant|wildlife animal 大象 动物
a fish|animal 鱼 动物
an insect|bug animal 昆虫 动物
a wild animal|wildlife 野生动物
a plate of food|meal dinner 美食 食物
fresh fruit|food 水果 食物
a drink|饮料 饮品
a person hiking|people walking 徒步 行走
a sporting event|sports 运动 比赛
a soccer game|football sports 足球 运动
a map|document 地图
a printed page|document text paper 文字 文档 纸张
a receipt|document text 发票 收据 文档
a sign with text|signboard 招牌 路牌 文字
a computer screenshot|screen document 截图 屏幕
a drawing|art illustration 插画 绘画
a dark empty scene|black 黑暗 黑屏
a blank white surface|white 空白 白色
a colorful test pattern|color bars 测试图 彩条
a blurry image|blur 模糊
"""


def prepare():
    import numpy as np
    import onnxruntime as ort

    fetch(folder / "face.onnx", yunet + "face_detection_yunet_2023mar.onnx",
          "8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4")
    fetch(folder / "vision.onnx", clip + "onnx/vision_model_quantized.onnx",
          "583fd1110a514667812fee7d684952aaf82a99b959760c8d7dca7e0ab9839299")
    text = fetch(folder / "text.onnx", clip + "onnx/text_model_quantized.onnx",
                 "73baab855d406190da9faa498cfedf65f15cf309f4cc7385b7b032e6d08e5c3a")
    tokenizer = fetch(folder / "tokenizer.json", clip + "tokenizer.json",
                      "f7f3b7af117d467b58374797691a6438d3e6b9e9cef800dfd5dced7f697a90cd")
    fetch(folder / "YuNet.txt", yunet + "LICENSE",
          "c83b8120c50ccbd4c4f96edf53141bdd566ebb8f8e9227e415326aa1b1aba958")
    fetch(folder / "CLIP.txt", "https://raw.githubusercontent.com/openai/CLIP/main/LICENSE",
          "987e63b32f6c89ff5160e429458a872ff048e6860b590a3912e938f9da8f14db")
    model = json.loads(tokenizer.read_text(encoding="utf-8"))["model"]
    vocab = model["vocab"]
    ranks = {pair: i for i, pair in enumerate(model["merges"])}

    def encode(word):
        # CLIP byte-pair merges for our fixed, lowercase ASCII vocabulary.
        assert word.isascii() and word.isalpha() and word.islower()
        parts = list(word)
        parts[-1] += "</w>"
        while len(parts) > 1:
            pairs = [a + " " + b for a, b in zip(parts, parts[1:])]
            pair = min(pairs, key=lambda p: ranks.get(p, len(ranks)))
            if pair not in ranks:
                break
            merged = []
            i = 0
            while i < len(parts):
                if i < len(pairs) and pairs[i] == pair:
                    merged.append(parts[i] + parts[i+1])
                    i += 2
                else:
                    merged.append(parts[i])
                    i += 1
            parts = merged
        return [vocab[p] for p in parts]

    session = ort.InferenceSession(str(text), providers=["CPUExecutionProvider"])
    records = []
    for row in tags.strip().splitlines():
        concept, aliases = row.split("|")
        prompts = ["a photo of " + concept, "video footage of " + concept]
        tokens = [[49406] + [t for word in p.split() for t in encode(word)] + [49407] for p in prompts]
        ids = np.array([seq + [0]*(77-len(seq)) for seq in tokens], dtype=np.int64)
        vectors = session.run(["text_embeds"], {"input_ids": ids})[0]
        mean = (vectors / np.linalg.norm(vectors, axis=1, keepdims=True)).mean(axis=0)
        records.append(dict(label=concept, aliases=aliases, vector=(mean / np.linalg.norm(mean)).tolist()))
    temp = folder / "labels.tmp"
    temp.write_text(json.dumps(records, ensure_ascii=False, allow_nan=False), encoding="utf-8")
    temp.replace(folder / "labels.json")


if __name__ == "__main__":
    prepare()
