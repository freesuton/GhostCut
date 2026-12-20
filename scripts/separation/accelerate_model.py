"""Specialize the pinned BandIt GRUs for the Mac worker. Keep the portable ONNX intact."""
import sys
import onnx

model = onnx.load(sys.argv[1])
consumed = {name for node in model.graph.node for name in node.input}
count = 0
for node in model.graph.node:
    if node.op_type != "GRU":
        continue
    attrs = {a.name: onnx.helper.get_attribute_value(a) for a in node.attribute}
    assert attrs == dict(direction=b"bidirectional", hidden_size=256, linear_before_reset=1)
    assert not node.input[4] and node.output[1] not in consumed
    assert any(n.op_type == "ConstantOfShape" and node.input[5] in n.output and
               all(onnx.numpy_helper.to_array(a.t).item() == 0 for a in n.attribute)
               for n in model.graph.node)
    del node.attribute[:]
    del node.input[4:]
    del node.output[1:]
    node.op_type = "BandItGRU"
    node.domain = "com.ghostcut"
    count += 1
assert count == 16
model.opset_import.append(onnx.helper.make_opsetid("com.ghostcut", 1))
onnx.checker.check_model(model)
onnx.save(model, sys.argv[2])
