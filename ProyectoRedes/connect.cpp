#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <iostream>
#include <string>
#include <vector>
#include <limits>
#include <thread>
#include <fstream>
#include <cmath>
#include <map>
#include <cstdint>
#include <cerrno>
#include <stdexcept>
#include <utility>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
using namespace std;

////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////
// /// DATOS DEL SERVIDOR Y FORMATO DEL PROTOCOLO //////////////
#define SERVER_IP "127.0.0.1"
#define PORT 8080
#define neuEntrada 8
#define BYTES_FLOAT 4
#define TAM_CANTIDAD 2
#define TAM_DIMENSION 3
////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////
static_assert(sizeof(float) == BYTES_FLOAT && numeric_limits<float>::is_iec559,
              "Se necesita float32 IEEE 754");

////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////
string zeroPad(int number, int size)
{
    string str = to_string(number);
    if (str.length() >= static_cast<size_t>(size))
        return str;
    return string(size - str.length(), '0') + str;
}
////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////
///// CONVERTIR LOS PESOS A 4 BYTES BINARIOS POR NUMERO ////////
string pesosABinario(const vector<float>& pesos)
{
    string binario;
    binario.reserve(pesos.size() * BYTES_FLOAT);

    for (float peso : pesos) {
        if (!isfinite(peso))
            throw runtime_error("Un peso contiene NaN o infinito");

        uint32_t bits;
        memcpy(&bits, &peso, BYTES_FLOAT);
        bits = htonl(bits);
        binario.append(reinterpret_cast<const char*>(&bits), BYTES_FLOAT);
    }
    return binario;
}
////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////


////////////////////////////////////////////////////////////////
// /// ARMAR EL PROTOCOLO A PARTIR DEL VECTOR DE PAIR //////////
// first = bytes exactos del campo; second = contenido del campo.
string armarProtocolos(char tipo, const vector<pair<int, string>>& datos)
{
    string protocolo;
    protocolo += tipo;

    for (const pair<int, string>& campo : datos) {
        if (campo.first < 0 || campo.second.size() != static_cast<size_t>(campo.first))
            throw runtime_error("Un campo no tiene el tamano esperado");
        protocolo += campo.second;
    }
    return protocolo;
}
////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////

/////////////////////////////////////////////////////////
// /// ENVIAR TODO EL PROTOCOLO POR TCP /////////////////
void enviarTodo(int socketCli, const string& protocolo)
{
    size_t enviados = 0;
    while (enviados < protocolo.size()) {
        ssize_t n = send(socketCli, protocolo.c_str() + enviados,
                         protocolo.size() - enviados, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            throw runtime_error("No se pudo enviar todo el protocolo TCP");
        enviados += static_cast<size_t>(n);
    }
}
////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////


////////////////////////////////////////////////////////////////
// /// ESPERAR Y RECIBIR TODA LA RESPUESTA TCP /////////////////
void recibirTodo(int socketCli, char* buffer, size_t cantidad)
{
    size_t recibidos = 0;
    while (recibidos < cantidad) {
        ssize_t n = recv(socketCli, buffer + recibidos, cantidad - recibidos, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            throw runtime_error("Conexion cerrada o respuesta TCP incompleta");
        recibidos += static_cast<size_t>(n);
    }
}
////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////


////////////////////////////////////////////////////////////////
// /// SEPARAR LA RESPUESTA SEGUN LOS TAMANOS CONOCIDOS ////////
vector<pair<int, string>> leerProtocolo(const vector<int>& tamanos,
                                      const string& buff)
{
    vector<pair<int, string>> data;
    if (buff.empty())
        throw runtime_error("Respuesta vacia");
    size_t pos = 1;  // El primer byte es el tipo P.

    for (int tamano : tamanos) {
        if (tamano < 0 || static_cast<size_t>(tamano) > buff.size() - pos)
            throw runtime_error("Campo fuera del buffer");
        string variable = buff.substr(pos, tamano);
        data.push_back({tamano, variable});
        pos += tamano;
    }
    if (pos != buff.size())
        throw runtime_error("Los campos no cubren toda la respuesta");
    return data;
}
////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////



////////////////////////////////////////////////////////////////
/////// /// RECONSTRUIR LOS FLOATS DE UNA CAPA ////////////////
vector<float> binarioAPesos(const string& binario)
{
    if (binario.size() % BYTES_FLOAT != 0)
        throw runtime_error("Bloque de pesos incompleto");

    vector<float> pesos(binario.size() / BYTES_FLOAT);
    for (size_t i = 0; i < pesos.size(); i++) {
        uint32_t bits;
        memcpy(&bits, binario.data() + i * BYTES_FLOAT, BYTES_FLOAT);
        bits = ntohl(bits);
        memcpy(&pesos[i], &bits, BYTES_FLOAT);
        if (!isfinite(pesos[i]))
            throw runtime_error("El servidor devolvio NaN o infinito");
    }
    return pesos;
}
////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////


////////////////////////////////////////////////////////////////
// //////// FUNCION PYTHON: SOLO RECIBE LOS PESOS /////////////
vector<vector<float>> enviar_matriz_pesos(const vector<vector<float>>& matriz_pesos)
{

    // /// DEDUCIR LAS DIMENSIONES A PARTIR DE LAS ENTRADAS ///
    // Ejemplo: 6216 pesos / 8 entradas = 777 neuronas.
    // La siguiente capa tendra 777 columnas, y asi sucesivamente.
    vector<pair<int, int>> dimensiones;
    int columnas = neuEntrada;

    for (const vector<float>& pesos : matriz_pesos) {
        if (pesos.empty() || pesos.size() % columnas != 0)
            throw runtime_error("Los pesos no coinciden con las entradas de la capa");
        size_t filas = pesos.size() / columnas;
        dimensiones.push_back({static_cast<int>(filas), columnas});
        columnas = static_cast<int>(filas);
    }

    //////////////////////////////////////////////////////////////////////////

    int socketCli;
    string protocolo;
    vector<pair<int, string>> data;
    struct sockaddr_in server_addr;
    socklen_t addr_len = sizeof(server_addr);
    (void)addr_len;

    if ((socketCli = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
        perror("Socket creation failed");
        exit(EXIT_FAILURE);
    }

    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(PORT);

    if (inet_pton(AF_INET, SERVER_IP, &server_addr.sin_addr) <= 0) {
        perror("Invalid IP address");
        close(socketCli);
        exit(EXIT_FAILURE);
    }

    if (connect(socketCli, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("Connection failed");
        close(socketCli);
        exit(EXIT_FAILURE);
    }

    try {
        // /// ARMAR LOS CAMPOS DE TODAS LAS CAPAS ///
        data.push_back({TAM_CANTIDAD,
                        zeroPad(static_cast<int>(matriz_pesos.size()), TAM_CANTIDAD)});

        for (size_t j = 0; j < matriz_pesos.size(); j++) {
            int filas = dimensiones[j].first;
            int columnas = dimensiones[j].second;
            string pesos = pesosABinario(matriz_pesos[j]);

            data.push_back({TAM_DIMENSION, zeroPad(filas, TAM_DIMENSION)});
            data.push_back({TAM_DIMENSION, zeroPad(columnas, TAM_DIMENSION)});
            data.push_back({static_cast<int>(pesos.size()), pesos});
        }

        protocolo = armarProtocolos('M', data);

        // /// ENVIAR LOS PESOS Y ESPERAR LA RESPUESTA ///
        enviarTodo(socketCli, protocolo);

        // Cada campo recibido debe tener el mismo tamano que el enviado.
        // Leemos campo por campo para detectar una cabecera incorrecta
        // antes de esperar pesos con dimensiones que no corresponden.
        string buffer = "P";
        recibirTodo(socketCli, buffer.data(), 1);
        if (buffer[0] != 'P')
            throw runtime_error("Se esperaba una respuesta P");

        vector<int> tamanos;
        for (size_t j = 0; j < data.size(); j++) {
            string campo(data[j].first, '\0');
            recibirTodo(socketCli, campo.data(), campo.size());

            // Campo 0: cantidad. Luego se repite filas, columnas, pesos.
            bool esPeso = (j > 0 && j % 3 == 0);
            if (!esPeso && campo != data[j].second)
                throw runtime_error("Cantidad o dimensiones recibidas incorrectas");

            buffer += campo;
            tamanos.push_back(data[j].first);
        }

        //////////////////////////////////////////////////////////////////////////

        // /// SEPARAR EL PROTOCOLO Y RECONSTRUIR LOS PESOS ///
        vector<pair<int, string>> respuesta = leerProtocolo(tamanos, buffer);
        vector<vector<float>> matriz_promediada;

        // Los campos de pesos ocupan las posiciones 3, 6, 9, ...
        for (size_t j = 0; j < matriz_pesos.size(); j++) {
            string pesos = respuesta[3 + j * 3].second;
            matriz_promediada.push_back(binarioAPesos(pesos));
        }

        // /// CERRAR LA CONEXION Y RETORNAR LAS LISTAS A PYTHON ///
        close(socketCli);
        return matriz_promediada;
    }
    catch (...) {
        // Cerrar tambien si falla el envio, la recepcion o el protocolo.
        close(socketCli);
        throw;
    }
}

// /// PERMITIR QUE PYTHON IMPORTE LA FUNCION DESDE EL MODULO connect ///
PYBIND11_MODULE(connect, m)
{
    m.def("enviar_matriz_pesos", &enviar_matriz_pesos,
          pybind11::arg("matriz_pesos"),
          pybind11::call_guard<pybind11::gil_scoped_release>());
}
