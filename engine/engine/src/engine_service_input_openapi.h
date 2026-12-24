// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#ifndef DM_ENGINE_SERVICE_INPUT_OPENAPI_H
#define DM_ENGINE_SERVICE_INPUT_OPENAPI_H

namespace dmInputService
{
    static const char INPUT_OPENAPI[] = R"json(
{
  "/input/capabilities": {
    "get": {
      "summary": "Get basic input support and limits",
      "description": "Device flags reflect the latest HID poll. A click also requires a drawable.",
      "responses": {
        "200": {
          "description": "Input capabilities",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "additionalProperties": false,
                "required": ["version", "click", "key", "text", "coordinates", "origin", "max_pending", "max_history", "max_text_bytes", "default_lease_ms", "max_lease_ms", "max_hold_ms"],
                "properties": {
                  "version": {"type": "integer", "enum": [1]},
                  "click": {"type": "boolean"},
                  "key": {"type": "boolean"},
                  "text": {"type": "boolean"},
                  "coordinates": {"type": "string", "enum": ["drawable"]},
                  "origin": {"type": "string", "enum": ["top-left"]},
                  "max_pending": {"type": "integer"},
                  "max_history": {"type": "integer"},
                  "max_text_bytes": {"type": "integer"},
                  "default_lease_ms": {"type": "integer"},
                  "max_lease_ms": {"type": "integer"},
                  "max_hold_ms": {"type": "integer"}
                }
              }
            }
          }
        },
        "400": {"description": "Unexpected request body"},
        "405": {"description": "Method not allowed"}
      }
    }
  },
  "/input/configure": {
    "put": {
      "summary": "Acquire or renew input control",
      "description": "Actions acquire or renew the same client and session lease. Renew before expiry during longer holds or queues. Expiry cancels all remaining work.",
      "parameters": [{"name": "X-Engine-Instance", "in": "header", "required": true, "schema": {"type": "string"}, "description": "Retain engine_instance_id from /state for all requests in the session."}],
      "requestBody": {
        "required": true,
        "content": {
          "application/json": {
            "schema": {
              "type": "object",
              "additionalProperties": false,
              "required": ["client_id", "session_id"],
              "properties": {
                "client_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "session_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "lease_ms": {"type": "integer", "minimum": 100, "maximum": 60000, "description": "Defaults to the current lease or 5000 for new control."}
              }
            }
          }
        }
      },
      "responses": {
        "200": {
          "description": "Controller lease",
          "content": {
            "application/json": {"schema": {"type": "object", "additionalProperties": false, "required": ["lease_ms"], "properties": {"lease_ms": {"type": "integer"}}}}
          }
        },
        "400": {"description": "Invalid request or missing engine instance"},
        "405": {"description": "Method not allowed"},
        "409": {"description": "Controller busy or no active lease"},
        "410": {"description": "Engine instance changed"},
        "413": {"description": "Body exceeds 8192 bytes"}
      }
    }
  },
  "/input/click": {
    "post": {
      "summary": "Queue a mouse click",
      "description": "Use top-left drawable pixel indices. Press and release occur on separate input updates. A supplied revision from /window is checked again before press.",
      "parameters": [{"$ref": "#/paths/~1input~1configure/put/parameters/0"}],
      "requestBody": {
        "required": true,
        "content": {
          "application/json": {
            "schema": {
              "type": "object",
              "additionalProperties": false,
              "required": ["client_id", "session_id", "x", "y"],
              "properties": {
                "client_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "session_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "request_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "x": {"type": "integer", "minimum": 0, "maximum": 32767},
                "y": {"type": "integer", "minimum": 0, "maximum": 32767},
                "button": {"type": "string", "enum": ["left", "right", "middle"], "default": "left"},
                "expected_window_revision": {"type": "string", "minLength": 1, "maxLength": 31, "pattern": "^[a-zA-Z0-9_.:-]+$"}
              }
            }
          }
        }
      },
      "responses": {
        "202": {
          "description": "Queued. Poll Location for completion.",
          "content": {"application/json": {"schema": {"$ref": "#/paths/~1input~1status~1{id}/get/responses/200/content/application~1json/schema"}}},
          "headers": {"Location": {"schema": {"type": "string"}}}
        },
        "400": {"description": "Invalid request or missing engine instance"},
        "405": {"description": "Method not allowed"},
        "409": {"description": "Controller busy, queue full or window revision changed"},
        "410": {"description": "Engine instance changed"},
        "413": {"description": "Body exceeds 8192 bytes"},
        "501": {"description": "Device or drawable unavailable"}
      }
    }
  },
  "/input/key": {
    "post": {
      "summary": "Queue a named key",
      "description": "Use an exact input binding key such as KEY_ENTER. A tap lasts one input update. Holds use elapsed monotonic time. The lease must remain valid through release.",
      "parameters": [{"$ref": "#/paths/~1input~1configure/put/parameters/0"}],
      "requestBody": {
        "required": true,
        "content": {
          "application/json": {
            "schema": {
              "type": "object",
              "additionalProperties": false,
              "required": ["client_id", "session_id", "key"],
              "properties": {
                "client_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "session_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "request_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "key": {"type": "string", "example": "KEY_UP"},
                "hold_ms": {"type": "integer", "minimum": 0, "maximum": 60000, "default": 0}
              }
            }
          }
        }
      },
      "responses": {
        "202": {"$ref": "#/paths/~1input~1click/post/responses/202"},
        "400": {"description": "Invalid request or missing engine instance"},
        "405": {"description": "Method not allowed"},
        "409": {"description": "Controller busy or queue full"},
        "410": {"description": "Engine instance changed"},
        "413": {"description": "Body exceeds 8192 bytes"},
        "501": {"description": "Keyboard unavailable"}
      }
    }
  },
  "/input/text": {
    "post": {
      "summary": "Queue literal UTF-8 text",
      "description": "Supply 1 to 4096 decoded UTF-8 bytes without NUL. The service splits text across input packets at character boundaries. Braces are literal.",
      "parameters": [{"$ref": "#/paths/~1input~1configure/put/parameters/0"}],
      "requestBody": {
        "required": true,
        "content": {
          "application/json": {
            "schema": {
              "type": "object",
              "additionalProperties": false,
              "required": ["client_id", "session_id", "text"],
              "properties": {
                "client_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "session_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "request_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "text": {"type": "string", "minLength": 1, "maxLength": 4096}
              }
            }
          }
        }
      },
      "responses": {
        "202": {"$ref": "#/paths/~1input~1click/post/responses/202"},
        "400": {"description": "Invalid request or missing engine instance"},
        "405": {"description": "Method not allowed"},
        "409": {"description": "Controller busy or queue full"},
        "410": {"description": "Engine instance changed"},
        "413": {"description": "Body exceeds 8192 bytes"},
        "500": {"description": "Cannot retain text"},
        "501": {"description": "Keyboard unavailable"}
      }
    }
  },
)json" R"json(
  "/input/status/{id}": {
    "get": {
      "summary": "Read an input receipt",
      "parameters": [{"name": "id", "in": "path", "required": true, "schema": {"type": "integer", "minimum": 1, "maximum": 4294967295}},{"$ref": "#/paths/~1input~1configure/put/parameters/0"}],
      "responses": {
        "200": {
          "description": "OK",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "additionalProperties": false,
                "required": [
                  "input_id",
                  "kind",
                  "state",
                  "queue_position",
                  "client_id",
                  "session_id",
                  "request_id",
                  "accepted_frame",
                  "accepted_time_us",
                  "start_frame",
                  "start_time_us",
                  "release_frame",
                  "release_time_us",
                  "reason"
                ],
                "properties": {
                  "input_id": {"type": "integer", "minimum": 1, "maximum": 4294967295},
                  "kind": {"type": "string", "enum": ["click", "key", "text"]},
                  "state": {"type": "string", "enum": ["accepted", "started", "cancelling", "released", "cancelled", "failed"]},
                  "queue_position": {"type": "integer", "minimum": 0, "maximum": 32, "description": "One-based while pending, zero for a terminal receipt."},
                  "client_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                  "session_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                  "request_id": {"type": "string", "description": "Caller correlation token, empty if omitted."},
                  "accepted_frame": {"type": "integer", "minimum": 0, "maximum": 4294967295},
                  "accepted_time_us": {"type": "integer", "format": "int64", "minimum": 0},
                  "start_frame": {"type": "integer", "minimum": 0, "maximum": 4294967295, "nullable": true},
                  "start_time_us": {"type": "integer", "format": "int64", "minimum": 0, "nullable": true},
                  "release_frame": {"type": "integer", "minimum": 0, "maximum": 4294967295, "nullable": true},
                  "release_time_us": {"type": "integer", "format": "int64", "minimum": 0, "nullable": true},
                  "reason": {"type": "string", "nullable": true}
                }
              }
            }
          }
        },
        "400": {"description": "Invalid request or missing engine instance"},
        "404": {"description": "Unknown input ID"},
        "405": {"description": "Method not allowed"},
        "410": {"description": "Instance changed or receipt evicted"}
      },
      "description": "accepted_frame counts completed engine frames. Start and release use the engine frame in which binding resolution sees the input. Times use monotonic microseconds. Released reports native completion only. Polling does not advance input."
    }
  },
  "/input/pending": {
    "get": {
      "summary": "Inspect the FIFO in execution order",
      "parameters": [{"$ref": "#/paths/~1input~1configure/put/parameters/0"}],
      "responses": {
        "200": {
          "description": "OK",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "additionalProperties": false,
                "required": ["pending"],
                "properties": {"pending": {"type": "array", "maxItems": 32, "items": {"$ref": "#/paths/~1input~1status~1{id}/get/responses/200/content/application~1json/schema"}}}
              }
            }
          }
        },
        "400": {"description": "Invalid request or missing engine instance"},
        "405": {"description": "Method not allowed"},
        "410": {"description": "Engine instance changed"}
      }
    }
  },
  "/input/cancel": {
    "post": {
      "summary": "Cancel a pending input",
      "description": "Queued actions are cancelled immediately. A started action remains cancelling through its next input update.",
      "parameters": [{"$ref": "#/paths/~1input~1configure/put/parameters/0"}],
      "requestBody": {
        "required": true,
        "content": {
          "application/json": {
            "schema": {
              "type": "object",
              "additionalProperties": false,
              "required": ["client_id", "session_id", "input_id"],
              "properties": {
                "client_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "session_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "input_id": {"type": "integer", "minimum": 1, "maximum": 4294967295}
              }
            }
          }
        }
      },
      "responses": {
        "200": {
          "description": "Cancellation receipt",
          "content": {"application/json": {"schema": {"$ref": "#/paths/~1input~1status~1{id}/get/responses/200/content/application~1json/schema"}}}
        },
        "400": {"description": "Invalid request or missing engine instance"},
        "404": {"description": "No pending action for this owner"},
        "405": {"description": "Method not allowed"},
        "409": {"description": "Controller busy or no active lease"},
        "410": {"description": "Engine instance changed"},
        "413": {"description": "Body exceeds 8192 bytes"}
      }
    }
  },
  "/input/flush": {
    "post": {
      "summary": "Cancel remaining input and relinquish control",
      "description": "A pending release precedes input from the next controller.",
      "parameters": [{"$ref": "#/paths/~1input~1configure/put/parameters/0"}],
      "requestBody": {
        "required": true,
        "content": {
          "application/json": {
            "schema": {
              "type": "object",
              "additionalProperties": false,
              "required": ["client_id", "session_id"],
              "properties": {
                "client_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"},
                "session_id": {"type": "string", "minLength": 1, "maxLength": 64, "pattern": "^[a-zA-Z0-9_.:-]+$"}
              }
            }
          }
        }
      },
      "responses": {
        "200": {
          "description": "Number of cancellation requests",
          "content": {
            "application/json": {"schema": {"type": "object", "additionalProperties": false, "required": ["cancelled"], "properties": {"cancelled": {"type": "integer"}}}}
          }
        },
        "400": {"description": "Invalid request or missing engine instance"},
        "405": {"description": "Method not allowed"},
        "409": {"description": "Controller busy or no active lease"},
        "410": {"description": "Engine instance changed"},
        "413": {"description": "Body exceeds 8192 bytes"}
      }
    }
  }
}
)json";
}

#endif
