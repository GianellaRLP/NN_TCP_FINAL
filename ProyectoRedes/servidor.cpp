#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#include <map>
#include <limits>
#include <cmath>
#include <cstdint>
#include <cerrno>
#include <stdexcept>
#include <utility>
#include <functional>
using namespace std;

// /// DATOS FIJOS DEL SERVIDOR ///
#define PORT 8080
#define DISPOSITIVOS 3
#define neuEntrada 8
#define neuSalida 2
#define BYTES_FLOAT 4
#define TAM_CANTIDAD 2
#define TAM_DIMENSION 3

// Capas ocultas flexibles: el protocolo indica cantidad, filas y columnas.
// Cada conexion envia un M completo y recibe un P; despues se cierra.
// Identidad por IP: se requieren tres IP diferentes en cada ronda.
// Los tres clientes deben entrenar la misma arquitectura y numero de pasos.
static_assert(sizeof(float) == BYTES_FLOAT && numeric_limits<float>::is_iec559,
              "Se necesita float32 IEEE 754");

// /// GUARDAR EL RESULTADO DE UN CLIENTE ///
struct DatosCliente {
    vector<pair<int, int>> dimensiones;
    vector<vector<float>> pesos;
    string error;
};

// /// RELLENAR LOS CAMPOS NUMERICOS CON CEROS A LA IZQUIERDA ///
string zeroPad(int number, int size)
{
    string str = to_string(number);
    if (str.length() >= static_cast<size_t>(size))
        return str;
    return string(size - str.length(), '0') + str;
}

// /// CONVERTIR LOS PESOS A 4 BYTES BINARIOS POR NUMERO ///
// Orden de red: big-endian. No se convierte a texto hexadecimal.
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

// /// ARMAR EL PROTOCOLO A PARTIR DEL VECTOR DE PAIR ///
// first = bytes exactos del campo; second = contenido del campo.
// Los numeros ya llegan rellenados mediante zeroPad.
// No agrega prefijos de longitud adicionales ni relleno '#'.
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

// /// ENVIAR TODO EL PROTOCOLO POR TCP ///
// send puede enviar solo una parte; continuamos desde donde quedo.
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

// /// ESPERAR Y RECIBIR TODA LA RESPUESTA TCP ///
// No supone que una llamada a recv entregue el mensaje completo.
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

// /// SEPARAR LA RESPUESTA SEGUN LOS TAMANOS CONOCIDOS ///
// Aqui tamanos contiene los bytes de cada campo, no de un prefijo.
vector<pair<int, string>> leerProtocolo(const vector<int>& tamanos,
                                      const string& buff)
{
    vector<pair<int, string>> data;
    if (buff.empty())
        throw runtime_error("Respuesta vacia");
    size_t pos = 1;  // El primer byte es el tipo M o P.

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

// /// RECONSTRUIR LOS FLOATS DE UNA CAPA ///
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
            throw runtime_error("Se recibio un peso con NaN o infinito");
    }
    return pesos;
}

//////////////////////////////////////////////////////////////////////////////

// /// LEER UN CAMPO DE TEXTO O BINARIO COMPLETO ///
string leerCampo(int socketCli, size_t cantidad)
{
    string campo(cantidad, '\0');
    recibirTodo(socketCli, campo.data(), cantidad);
    return campo;
}

// /// INTERPRETAR LOS CAMPOS NUMERICOS DE LA CABECERA ///
int leerNumero(const string& campo)
{
    if (campo.empty() || campo.find_first_not_of("0123456789") != string::npos)
        throw runtime_error("Campo numerico invalido");
    int numero = stoi(campo);
    if (numero == 0)
        throw runtime_error("La cantidad o dimension no puede ser cero");
    return numero;
}

// /// UN THREAD RECIBE UN PROTOCOLO COMPLETO DE UN CLIENTE ///
// Cada hilo escribe en SU DatosCliente, sin modificar los de otros hilos.
// main espera con join antes de consultar esos datos.
void ThreadReadClient(int socketCli, DatosCliente& cliente)
{
    try {
        string buffer = leerCampo(socketCli, 1);
        if (buffer[0] != 'M')
            throw runtime_error("Se esperaba un protocolo M");

        string campo = leerCampo(socketCli, TAM_CANTIDAD);
        int cantidad = leerNumero(campo);
        buffer += campo;
        vector<int> tamanos = {TAM_CANTIDAD};
        int columnasEsperadas = neuEntrada;

        // /// RECIBIR LAS DIMENSIONES Y LOS PESOS DE CADA CAPA ///
        for (int j = 0; j < cantidad; j++) {
            string textoFilas = leerCampo(socketCli, TAM_DIMENSION);
            string textoColumnas = leerCampo(socketCli, TAM_DIMENSION);
            int filas = leerNumero(textoFilas);
            int columnas = leerNumero(textoColumnas);

            if (columnas != columnasEsperadas)
                throw runtime_error("Las capas no conectan o las entradas no son 8");
            if (j == cantidad - 1 && filas != neuSalida)
                throw runtime_error("La ultima capa debe tener 2 salidas");

            int bytesPesos = filas * columnas * BYTES_FLOAT;
            buffer += textoFilas;
            buffer += textoColumnas;
            buffer += leerCampo(socketCli, bytesPesos);

            tamanos.push_back(TAM_DIMENSION);
            tamanos.push_back(TAM_DIMENSION);
            tamanos.push_back(bytesPesos);
            cliente.dimensiones.push_back({filas, columnas});
            columnasEsperadas = filas;
        }

        // /// REUTILIZAR EL LECTOR Y CONVERTIR LOS PESOS A FLOAT ///
        vector<pair<int, string>> data = leerProtocolo(tamanos, buffer);
        for (int j = 0; j < cantidad; j++)
            cliente.pesos.push_back(binarioAPesos(data[3 + j * 3].second));
    }
    catch (const exception& e) {
        cliente.error = e.what();
    }
}

// /// UN THREAD ENVIA EL MISMO PROMEDIO A UN CLIENTE ///
void ThreadSendClient(int socketCli, const string& protocolo, string& error)
{
    try {
        enviarTodo(socketCli, protocolo);
    }
    catch (const exception& e) {
        error = e.what();
    }
}

//////////////////////////////////////////////////////////////////////////////

int main()
{
    // /// CREAR EL SOCKET TCP DEL SERVIDOR ///
    int ServerSocket = socket(PF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ServerSocket < 0) {
        perror("can not create socket");
        return EXIT_FAILURE;
    }

    // Permite volver a iniciar el servidor usando el mismo puerto.
    int reutilizar = 1;
    if (setsockopt(ServerSocket, SOL_SOCKET, SO_REUSEADDR,
                   &reutilizar, sizeof(reutilizar)) < 0) {
        perror("setsockopt failed");
        close(ServerSocket);
        return EXIT_FAILURE;
    }

    struct sockaddr_in stSockAddr;
    memset(&stSockAddr, 0, sizeof(stSockAddr));
    stSockAddr.sin_family = AF_INET;
    stSockAddr.sin_port = htons(PORT);
    stSockAddr.sin_addr.s_addr = INADDR_ANY;

    if (bind(ServerSocket, (const struct sockaddr*)&stSockAddr,
             sizeof(stSockAddr)) < 0) {
        perror("error bind failed");
        close(ServerSocket);
        return EXIT_FAILURE;
    }
    if (listen(ServerSocket, 10) < 0) {
        perror("error listen failed");
        close(ServerSocket);
        return EXIT_FAILURE;
    }

    cout << "Servidor TCP activo en el puerto " << PORT << endl;
    unsigned long long ronda = 1;

    // /// PERMANECER ACTIVO Y REPETIR LAS RONDAS ///
    for (;;) {
        cout << "\n/// RONDA " << ronda++ << ": esperando 3 dispositivos ///" << endl;

        map<string, int> ListOfCli;  // IP -> socket; solo main modifica este map.
        vector<int> sockets;
        vector<string> direcciones;
        vector<DatosCliente> clientes(DISPOSITIVOS);
        vector<thread> hilos;

        // /// ACEPTAR TRES IP DIFERENTES Y RECIBIR EN PARALELO ///
        while (sockets.size() < DISPOSITIVOS) {
            struct sockaddr_in direccion;
            socklen_t tamDireccion = sizeof(direccion);
            int ClientSocket = accept(ServerSocket, (struct sockaddr*)&direccion,
                                      &tamDireccion);
            if (ClientSocket < 0) {
                if (errno != EINTR)
                    perror("error accept failed");
                continue;
            }

            char textoIP[INET_ADDRSTRLEN];
            if (inet_ntop(AF_INET, &direccion.sin_addr, textoIP, sizeof(textoIP)) == nullptr) {
                close(ClientSocket);
                continue;
            }


            //Diferentes dispositivos
            //string ip = textoIP;



            // Un solo dispositivo
            string ip = string(textoIP) + ":" + to_string(ntohs(direccion.sin_port));

            if (ListOfCli.count(ip) > 0) {
                cout << "Conexion rechazada: " << ip
                     << " ya participa en esta ronda" << endl;
                close(ClientSocket);
                continue;
            }

            size_t indice = sockets.size();
            ListOfCli[ip] = ClientSocket;
            sockets.push_back(ClientSocket);
            direcciones.push_back(ip);
            cout << "Cliente " << indice + 1 << ": " << ip << endl;
            hilos.emplace_back(ThreadReadClient, ClientSocket, ref(clientes[indice]));
        }

        // /// ESPERAR LOS TRES PROTOCOLOS COMPLETOS ///
        // join espera a cada hilo; los tres ya se estan ejecutando en paralelo.
        for (thread& hilo : hilos)
            hilo.join();
        hilos.clear();

        bool correctos = true;
        for (int j = 0; j < DISPOSITIVOS; j++) {
            if (!clientes[j].error.empty()) {
                cerr << "Error de " << direcciones[j] << ": "
                     << clientes[j].error << endl;
                correctos = false;
            }
        }

        // /// COMPROBAR QUE LOS TRES USEN LA MISMA ARQUITECTURA ///
        if (correctos) {
            for (int j = 1; j < DISPOSITIVOS; j++) {
                if (clientes[j].dimensiones != clientes[0].dimensiones) {
                    cerr << "Las arquitecturas de los clientes no coinciden" << endl;
                    correctos = false;
                }
            }
        }

        if (!correctos) {
            // No se promedia una ronda incompleta o incompatible.
            for (int socketCli : sockets)
                close(socketCli);
            cerr << "Ronda descartada. El servidor sigue activo." << endl;
            continue;
        }

        try {
            // /// PROMEDIAR CADA PESO DE CADA CAPA ENTRE LOS TRES ///
            vector<vector<float>> matriz_promediada = clientes[0].pesos;
            for (size_t capa = 0; capa < matriz_promediada.size(); capa++) {
                for (size_t peso = 0; peso < matriz_promediada[capa].size(); peso++) {
                    // Acumular en double evita desbordar al sumar floats grandes.
                    double suma = 0.0;
                    for (int cliente = 0; cliente < DISPOSITIVOS; cliente++)
                        suma += clientes[cliente].pesos[capa][peso];
                    matriz_promediada[capa][peso] = static_cast<float>(suma / DISPOSITIVOS);
                }
            }

            // /// ARMAR EL PROTOCOLO P CON EL VECTOR DE PAIR ///
            vector<pair<int, string>> data;
            data.push_back({TAM_CANTIDAD,
                            zeroPad(static_cast<int>(matriz_promediada.size()), TAM_CANTIDAD)});

            for (size_t j = 0; j < matriz_promediada.size(); j++) {
                int filas = clientes[0].dimensiones[j].first;
                int columnas = clientes[0].dimensiones[j].second;
                string pesos = pesosABinario(matriz_promediada[j]);
                data.push_back({TAM_DIMENSION, zeroPad(filas, TAM_DIMENSION)});
                data.push_back({TAM_DIMENSION, zeroPad(columnas, TAM_DIMENSION)});
                data.push_back({static_cast<int>(pesos.size()), pesos});
            }
            string protocolo = armarProtocolos('P', data);
            cout << "Tres protocolos completos. Promediadas "
                 << matriz_promediada.size() << " matrices." << endl;

            // /// BROADCAST: ENVIAR EL MISMO P A LOS TRES SOCKETS TCP ///
            // TCP no tiene broadcast nativo: enviamos por cada conexion.
            vector<string> erroresEnvio(DISPOSITIVOS);
            for (int j = 0; j < DISPOSITIVOS; j++)
                hilos.emplace_back(ThreadSendClient, sockets[j], cref(protocolo),
                                   ref(erroresEnvio[j]));
            for (thread& hilo : hilos)
                hilo.join();
            hilos.clear();

            for (int j = 0; j < DISPOSITIVOS; j++) {
                if (erroresEnvio[j].empty())
                    cout << "P enviado a " << direcciones[j] << ": "
                         << protocolo.size() << " bytes" << endl;
                else
                    cerr << "Error al enviar a " << direcciones[j] << ": "
                         << erroresEnvio[j] << endl;
            }
        }
        catch (const exception& e) {
            cerr << "Error en la ronda: " << e.what() << endl;
        }

        // /// CERRAR SOLO LAS CONEXIONES DE ESTA RONDA ///
        // connect.cpp abrira nuevas conexiones para la siguiente fila.
        for (int socketCli : sockets)
            close(socketCli);
    }
}
