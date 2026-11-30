from setuptools import setup
from pybind11.setup_helpers import Pybind11Extension, build_ext

# /// DEFINIR EL MODULO C++ QUE PYTHON PODRA IMPORTAR ///
modulo = Pybind11Extension(
    "connect",                  # Nombre usado en: from connect import ...
    ["connect.cpp"],            # Archivo C++ que se compilara.
    cxx_std=17,
)

# /// CONFIGURAR LA COMPILACION ///
# Ejecutar: python3 setup.py build_ext --inplace
setup(
    name="connect",
    version="1.0",
    ext_modules=[modulo],
    cmdclass={"build_ext": build_ext},
)
