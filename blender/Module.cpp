#include <Python.h>
#include <sstream>

#include "MaterialSet.hpp"
#include "RetroTexture.hpp"

namespace {
using namespace retro;
struct SDecref {
  void operator()(PyObject* object) const { Py_XDECREF(object); }
};
using PyRef = std::unique_ptr< PyObject, SDecref >;

PyObject* Samples(PyObject*, PyObject* args) {
  const char *reference, *root;
  if (!PyArg_ParseTuple(args, "ss", &reference, &root))
    return nullptr;
  try {
    SAssetPools pools;
    std::vector< std::string > labels;
    auto set = LoadMaterialSet(ResolveProjectPath(root, reference), root, pools, &labels);
    PyRef materials(PyList_New(0));
    if (!materials)
      return nullptr;
    for (size_t slot = 0; slot < set.size(); ++slot) {
      const auto& binding = set[slot];
      PyRef samples(PyList_New(0));
      if (!samples)
        return nullptr;
      for (const auto& stage : AsTuple(binding->setup->material.mFields.at(1))) {
        const auto& order = AsTuple(AsTuple(stage).at(2));
        auto coord = AsEnum< gx::TexCoordId >(order.at(0), "TexCoordId");
        auto map = AsEnum< gx::TexMapId >(order.at(1), "TexMapId");
        if (unsigned(map) == 255 || unsigned(coord) == 255) {
          if (PyList_Append(samples.get(), Py_None) < 0)
            return nullptr;
          continue;
        }
        const auto& uv = binding->uvSlots.at(unsigned(coord));
        auto src = uv.source;

        PyRef animation;
        if (uv.animationIndex) {
          const auto& anim = binding->animations.at(*uv.animationIndex);
          PyRef parameters(PyList_New(0));
          if (!parameters)
            return nullptr;
          for (float value : anim.parameters) {
            PyRef number(PyFloat_FromDouble(value));
            if (!number || PyList_Append(parameters.get(), number.get()) < 0)
              return nullptr;
          }
          animation.reset(Py_BuildValue("(iO)", int(anim.mode), parameters.get()));
          if (!animation)
            return nullptr;
        }
        PyRef sample(Py_BuildValue("(siO)", binding->textures.at(unsigned(map))->c_str(), int(src),
                                   animation ? animation.get() : Py_None));
        if (!sample || PyList_Append(samples.get(), sample.get()) < 0)
          return nullptr;
      }
      Document shader;
      shader.mTypeName = "chirp_material";
      auto& section = shader.mSections.emplace_back();
      section.mName = "materials";
      section.mRows.push_back(binding->setup->material);
      section.mRows.back().mFields[0] = MakeValue(labels[slot]);
      std::ostringstream text;
      WriteDocument(text, shader);
      PyRef material(Py_BuildValue("(sO)", text.str().c_str(), samples.get()));
      if (!material || PyList_Append(materials.get(), material.get()) < 0)
        return nullptr;
    }
    return materials.release();
  } catch (const std::exception& e) {
    PyErr_SetString(PyExc_ValueError, e.what());
    return nullptr;
  }
}

PyObject* PreviewImage(PyObject*, PyObject* args) {
  const char *reference, *root, *directory;
  if (!PyArg_ParseTuple(args, "sss", &reference, &root, &directory))
    return nullptr;
  try {
    auto path = ResolveProjectPath(root, reference);
    auto doc = ReadProjectDocument(path, root);
    auto image = [&] {
      if (doc.mTypeName == "chirp_texture")
        return LoadTextureComponent(reference, root).GetMipImage(0);
      Require(doc.mTypeName == "retro_texture", "expected a texture CHIRM");
      auto source = LoadRetroTexture(path, root);
      auto base = source.texture.GetMipImage(0);
      if (!source.palette)
        return base;
      auto format = source.palette->GetFormat();
      auto palette = format == gx::TexFmt::IA8      ? gx::PaletteFmt::IA8
                     : format == gx::TexFmt::RGB565 ? gx::PaletteFmt::RGB565
                                                    : gx::PaletteFmt::RGB5A3;
      gx::ChirpTexture result(base.GetName(), base.GetWidth(), base.GetHeight(), base.GetFormat(),
                              palette, 1, base.GetWrapS(), base.GetWrapT(), base.GetMinFilter(),
                              base.GetMagFilter(), base.GetAnisotropy(), 0, 0, 0, false, false);
      result.GetImageData() = std::move(base.GetImageData());
      result.GetPaletteData() = source.GetPaletteData();
      return result;
    }();
    auto output =
        fs::path(directory) / (image.GetFormat() == gx::TexFmt::CMPR ? "image.dds" : "image.tga");
    image.ExportImage(output);
    return Py_BuildValue("(siii)", output.string().c_str(), int(image.GetWrapS()),
                         int(image.GetWrapT()), int(image.GetMagFilter()));
  } catch (const std::exception& e) {
    PyErr_SetString(PyExc_ValueError, e.what());
    return nullptr;
  }
}
PyMethodDef methods[] = {
    {"samples", Samples, METH_VARARGS,
     "Resolve the texture and UV channel for each TEV texture stage."},
    {"preview_image", PreviewImage, METH_VARARGS, "Decode the base level for Blender."},
    {}};
PyModuleDef module = {PyModuleDef_HEAD_INIT, "_retro", nullptr, -1, methods};
} // namespace
PyMODINIT_FUNC PyInit__retro() { return PyModule_Create(&module); }
