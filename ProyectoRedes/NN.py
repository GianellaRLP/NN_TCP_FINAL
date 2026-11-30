import sys
import torch
import torch.nn as nn
import numpy as np
import pandas as pd
from connect import enviar_matriz_pesos

# REDES Y COMUNICACIONES 2026-2
# Integrantes:
#- RETAMOZO VASQUEZ, SANTIAGO SEBASTIAN
#- ROSAS LIPA, GIANELLA ARIANA 
#- SALAS RAMOS, RODRIGO EMANUEL SANTIAGO

neuronas = [8, 777, 333, 100, 50, 2]

#################################################################################################
#################################################################################################

# /// RECIBIR POR TERMINAL Y LEER EL ARCHIVO CSV ///
# Ejecutar: python NN.py "archivo.csv"
if len(sys.argv) != 2:
    sys.exit('Uso: python NN.py "archivo.csv"')

archivo = sys.argv[1]
datos = pd.read_csv(archivo)

columna_salida = "Diagnosis"
X = datos.drop(columns=[columna_salida]).to_numpy(dtype=float)
etiquetas = datos[columna_salida].to_numpy(dtype=float)

if len(X) == 0 or X.shape[1] == 0:
    sys.exit("El CSV debe contener filas y columnas de entrada.")
if not np.isfinite(X).all() or not np.isfinite(etiquetas).all():
    sys.exit("El CSV contiene valores vacios o no finitos.")
if not np.isin(etiquetas, [0, 1]).all():
    sys.exit("La columna de salida debe contener solamente 0 o 1.")
etiquetas = etiquetas.astype(int)

# /// NORMALIZAR LAS ENTRADAS DEL CSV ENTRE 0 Y 1 ///
minimos = X.min(axis=0)
rangos = X.max(axis=0) - minimos
rangos[rangos == 0] = 1
X = (X - minimos) / rangos

# X = Data set a leer


#################################################################################################
#################################################################################################


# /// DEFINICION DE LA ESTRUCTURA DE LA RED ///

capas = nn.ModuleList()
for j in range(len(neuronas) - 1):
    capas.append(nn.Linear(neuronas[j], neuronas[j + 1], bias=False))

relu = nn.ReLU()
entradas = torch.tensor(X, dtype=torch.float32)
respuestas = torch.tensor(etiquetas, dtype=torch.long)


#################################################################################################
#################################################################################################


# /// FUNCION DE PERDIDA Y ACTUALIZACION DE PESOS ///
criterio = nn.CrossEntropyLoss()
optimizador = torch.optim.SGD(capas.parameters(), lr=0.01)


#################################################################################################
#################################################################################################


# /// ENTRENAMIENTO: FORWARD Y BACKPROPAGATION ///
error_total = 0.0

# Una sola pasada por el CSV.
for i in range(len(entradas)):
    x = entradas[i:i + 1]
    respuesta = respuestas[i:i + 1]

    # Limpiar el entrenamiento anterior.
    optimizador.zero_grad()

    # /// FORWARD ///
    salida = x
    for j in range(len(capas)):
        salida = capas[j](salida)
        if j < len(capas) - 1:
            salida = relu(salida)

    # ///  PERDIDA Y BACKPROPAGATION ///
    loss = criterio(salida, respuesta)
    loss.backward()

    # /// ACTUALIZAR LOS PESOS ///
    optimizador.step()

    ##############################################################################
    ##############################################################################

    # /// EXTRAER LOS PESOS EN UNA MATRIZ ///
    #reshape(-1) pone los pesos de una capa en una sola fila
    matriz_pesos = []
    for capa in capas:
        pesos = capa.weight.detach().cpu().reshape(-1).tolist()
        matriz_pesos.append(pesos)

    ##############################################################################
    ##############################################################################

    # /// LLAMADA FUNCION C++ Y ESPERAR LOS PESOS PROMEDIADOS ///
    matriz_promediada = enviar_matriz_pesos(matriz_pesos)



    ##############################################################################
    ##############################################################################

    # /// VERIFICAR QUE REGRESEN LAS MISMAS CANTIDADES DE PESOS ///
    if len(matriz_promediada) != len(capas):
        raise ValueError("La cantidad de capas recibidas no coincide")

    pesos_recibidos = []
    for capa, pesos in zip(capas, matriz_promediada):
        if len(pesos) != capa.weight.numel():
            raise ValueError("La cantidad de pesos de una capa no coincide")

        nuevos_pesos = torch.tensor(
            pesos, dtype=capa.weight.dtype, device=capa.weight.device
        ).reshape_as(capa.weight)

        if not torch.isfinite(nuevos_pesos).all():
            raise ValueError("Se recibieron pesos con NaN o infinito")
        pesos_recibidos.append(nuevos_pesos)
        
    ##############################################################################
    ##############################################################################

    # /// ACTUALIZAR CON PESOS PROMEDIADOS ///
    with torch.no_grad():
        for capa, nuevos_pesos in zip(capas, pesos_recibidos):
            capa.weight.copy_(nuevos_pesos)

    ###############################################################
    ###############################################################

    error_total += loss.item()

    if (i + 1) % 100 == 0 or i + 1 == len(entradas):
        print(f"Filas entrenadas: {i + 1}/{len(entradas)} | "
              f"Error promedio: {error_total / (i + 1):.6f}")

        
    ###############################################################
    ###############################################################
print("Entrenamiento terminado :D")

##############################################################################
##############################################################################

# /// LEER LOS DATOS DE PRUEBA ///
datos_test = pd.read_csv("test.csv")

# Usar las mismas columnas y el mismo orden que en entrenamiento.
columnas_entrada = datos.drop(columns=[columna_salida]).columns
X_test = datos_test[columnas_entrada].to_numpy(dtype=float)
etiquetas_test = datos_test[columna_salida].to_numpy(dtype=float)

if len(X_test) == 0:
    sys.exit("El archivo test.csv no contiene datos.")
if not np.isfinite(X_test).all() or not np.isfinite(etiquetas_test).all():
    sys.exit("test.csv contiene valores vacios o no finitos.")
if not np.isin(etiquetas_test, [0, 1]).all():
    sys.exit("Las etiquetas de test.csv deben ser 0 o 1.")

# /// NORMALIZAR CON LOS VALORES DEL ENTRENAMIENTO ///
# No calcular nuevos minimos ni rangos usando los datos de prueba.
X_test = (X_test - minimos) / rangos

entradas_test = torch.tensor(X_test, dtype=torch.float32)
respuestas_test = torch.tensor(etiquetas_test, dtype=torch.long)

##############################################################################
##############################################################################

# /// TESTEO: SOLO FORWARD, SIN MODIFICAR LOS PESOS ///
capas.eval()

with torch.no_grad():
    salida = entradas_test

    for j in range(len(capas)):
        salida = capas[j](salida)
        if j < len(capas) - 1:
            salida = relu(salida)

    # Elegir la clase cuya salida sea mayor: 0 o 1.
    predicciones = salida.argmax(dim=1)

    aciertos = (predicciones == respuestas_test).sum().item()
    total = len(respuestas_test)
    exactitud = 100 * aciertos / total

# /// MOSTRAR EL RESULTADO DEL TESTEO ///
print(f"Datos de prueba: {total}")
print(f"Predicciones correctas: {aciertos}")
print(f"Exactitud (accuracy): {exactitud:.2f}%")

