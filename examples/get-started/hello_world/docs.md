# CLAUDE.md — Tank Monitor Server (Node.js)

## Contexto del proyecto

Servidor Node.js corriendo en una Raspberry Pi. Forma parte de un sistema de monitoreo de tanque de agua donde el control real lo hace un ESP8266. Este servidor es **no crítico**: si cae, el motor sigue funcionando. Su rol es registro, análisis y notificación.

---

## Stack

- **Runtime**: Node.js
- **Broker MQTT**: Mosquitto (local, misma Raspberry Pi)
- **Base de datos**: SQLite (via `better-sqlite3`)
- **Email**: Nodemailer
- **MQTT client**: `mqtt` (npm)

---

## Arquitectura general

```
ESP8266
  └── publica por MQTT → Mosquitto (Raspberry Pi)
                              └── Node.js se suscribe
                                    ├── guarda en SQLite
                                    ├── detecta eventos
                                    └── envía emails (solo alertas críticas)
```

**Regla fundamental**: el ESP8266 es el cerebro del control. Node.js solo escucha, guarda y notifica.

---

## Estructura de carpetas

```
src/
├── db/
│   ├── schema.js          # Definición de tablas y migrations
│   └── queries.js         # Funciones de acceso a SQLite
├── mqtt/
│   ├── client.js          # Conexión y reconexión al broker
│   └── handlers.js        # Lógica por tópico recibido
├── stats/
│   └── index.js           # Cálculo de estadísticas
├── alerts/
│   ├── detector.js        # Detección de eventos relevantes
│   └── mailer.js          # Envío de emails
├── config.js              # Variables de entorno y constantes
└── index.js               # Entry point
```

---

## Base de datos SQLite

### `sensor_readings`

| columna       | tipo    | notas                              |
|---------------|---------|------------------------------------|
| `id`          | INTEGER | PK autoincrement                   |
| `timestamp`   | TEXT    | ISO 8601, UTC                      |
| `device_id`   | TEXT    | ej: `esp8266-tank-01`              |
| `sensor_type` | TEXT    | `ultrasonic_top` / `ultrasonic_bottom` |
| `value`       | REAL    | distancia en cm                    |

### `events`

| columna      | tipo    | notas                                     |
|--------------|---------|-------------------------------------------|
| `id`         | INTEGER | PK autoincrement                          |
| `timestamp`  | TEXT    | ISO 8601, UTC                             |
| `event_type` | TEXT    | ej: `motor_on`, `tank_full`, `disconnect` |
| `data_json`  | TEXT    | JSON con contexto del evento              |

### `device_state`

| columna           | tipo | notas                                  |
|-------------------|------|----------------------------------------|
| `device_id`       | TEXT | PK                                     |
| `last_seen`       | TEXT | timestamp del último mensaje recibido  |
| `motor_state`     | TEXT | `on` / `off` / `unknown`               |
| `last_values_json`| TEXT | JSON con últimas lecturas de sensores  |

---

## Tópicos MQTT

| tópico                | dirección     | descripción                        |
|-----------------------|---------------|------------------------------------|
| `tank/sensor/top`     | ESP → server  | lectura ultrasónico superior (cm)  |
| `tank/sensor/bottom`  | ESP → server  | lectura ultrasónico inferior (cm)  |
| `tank/motor/state`    | ESP → server  | `on` / `off`                       |
| `tank/heartbeat`      | ESP → server  | presencia del dispositivo          |

---

## Lógica de alertas por email

Enviar email **solo** cuando:
- El motor lleva más de N minutos en `on` sin que el nivel cambie (posible falla)
- El tanque lleva más de N horas vacío
- El ESP dejó de enviar heartbeats por más de N minutos (dispositivo caído)
- Cualquier evento marcado como crítico en `events`

**No** enviar email por lecturas rutinarias ni cambios normales de estado.

---

## Resiliencia

- El ESP funciona de forma autónoma sin la Raspberry Pi
- Si Mosquitto o Node.js caen, el motor no se ve afectado
- El ESP puede almacenar un buffer local si MQTT no está disponible y reenviar al reconectar
- Node.js debe manejar reconexión automática al broker MQTT con backoff exponencial

---

## Variables de entorno (`.env`)

```env
MQTT_BROKER=mqtt://localhost:1883
SQLITE_PATH=./data/tank.db
EMAIL_FROM=alerta@dominio.com
EMAIL_TO=destinatario@dominio.com
SMTP_HOST=smtp.ejemplo.com
SMTP_PORT=587
SMTP_USER=usuario
SMTP_PASS=contraseña
DEVICE_TIMEOUT_MINUTES=10
MOTOR_STUCK_MINUTES=30
TANK_EMPTY_HOURS=6
```

---

## Convenciones

- Todo timestamp guardado en UTC (ISO 8601)
- `better-sqlite3` para queries síncronas — no usar drivers async con SQLite acá
- Handlers MQTT deben ser funciones puras y testeables, sin side effects mezclados
- Logs básicos con timestamp a stdout (sin librerías de logging pesadas)
- El servidor no publica nada a MQTT — solo escucha
