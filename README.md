[README.md](https://github.com/user-attachments/files/35588542/README.md)
# NN_FINAL
# Red neuronal distribuida por TCP

Guía de instalación, compilación y ejecución local de un servidor C++ y tres clientes Python.

**Requisitos:** Ubuntu o Ubuntu en WSL, Python 3 y conexión a Internet para instalar dependencias. Ejecutar los comandos en una terminal de Ubuntu/WSL.

## 1. Preparar el proyecto

Instalar las herramientas necesarias:

```bash
sudo apt update
sudo apt install -y build-essential python3-dev python3-venv python3-pip unzip
```

Si el proyecto se entrega en ZIP, abrir una terminal en la carpeta que contiene el archivo y ejecutar:

```bash
unzip "proyecto.zip" -d proyecto
cd proyecto
```

Reemplazar `proyecto.zip` por el nombre del archivo recibido. Si el ZIP contiene una carpeta adicional, entrar en ella hasta encontrar `setup.py`. Si el proyecto ya está descomprimido, abrir directamente una terminal en esa carpeta.

La carpeta de trabajo debe contener:

- `NN.py`
- `connect.cpp`
- `servidor.cpp`
- `setup.py`
- `cliente_1.csv`, `cliente_2.csv`, `cliente_3.csv`
- `test.csv`

## 2. Crear el entorno e instalar dependencias

Desde la carpeta del proyecto:

```bash
python3 -m venv .venv
source .venv/bin/activate
python3 -m pip install --upgrade pip setuptools wheel
python3 -m pip install pybind11 numpy pandas
python3 -m pip install torch --index-url https://download.pytorch.org/whl/cpu
```

La instalación de PyTorch utiliza CPU. Estos pasos se realizan una sola vez por entorno.

## 3. Compilar

Con el entorno virtual activado:

```bash
g++ -std=c++17 -O2 -pthread servidor.cpp -o servidor
python3 setup.py build_ext --inplace
```

Se generan el ejecutable `servidor` y el módulo `connect...so`. Compilar el módulo en el equipo donde se ejecutará, utilizando el mismo entorno Python.

Comprobar que puede importarse:

```bash
python3 -c "from connect import enviar_matriz_pesos; print('Compilacion correcta')"
```

## 4. Ejecutar en cuatro terminales

Abrir las cuatro terminales en la carpeta que contiene los archivos del proyecto. Para ejecución local, `connect.cpp` debe usar `SERVER_IP "127.0.0.1"` y el puerto `8080`, igual que el servidor.

**Terminal 1 — iniciar primero el servidor:**

```bash
./servidor
```

**Terminal 2 — cliente 1:**

```bash
source .venv/bin/activate
python3 NN.py cliente_1.csv
```

**Terminal 3 — cliente 2:**

```bash
source .venv/bin/activate
python3 NN.py cliente_2.csv
```

**Terminal 4 — cliente 3:**

```bash
source .venv/bin/activate
python3 NN.py cliente_3.csv
```

El entrenamiento avanza cuando participan los tres clientes. Los tres CSV de entrenamiento deben tener la misma cantidad de filas y las mismas columnas.

Al finalizar, cada cliente evalúa automáticamente `test.csv` e imprime la exactitud. El servidor continúa esperando nuevas conexiones; para detenerlo, presionar `Ctrl+C`.

## 5. Volver a compilar después de cambios

- Si cambia `servidor.cpp`, repetir el comando de `g++`.
- Si cambia `connect.cpp`, ejecutar `python3 setup.py build_ext --inplace --force` con `.venv` activado.
- Si cambia únicamente `NN.py`, volver a ejecutar los clientes; no es necesario recompilar C++.
