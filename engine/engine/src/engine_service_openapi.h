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

#ifndef DM_ENGINE_SERVICE_OPENAPI_H
#define DM_ENGINE_SERVICE_OPENAPI_H

namespace dmEngineService
{

    static const char PING_OPENAPI[] = R"json(
{
  "/ping": {
    "get": {
      "summary": "Check that the engine is responding",
      "responses": {
        "200": {
          "description": "OK",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              },
              "example": "PONG\n"
            }
          }
        }
      }
    }
  }
}
)json";

    static const char INFO_OPENAPI[] = R"json(
{
  "/info": {
    "get": {
      "summary": "Get engine version, platform and log port",
      "responses": {
        "200": {
          "description": "OK",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "required": [
                  "version",
                  "platform",
                  "sha1",
                  "log_port",
                  "service_api_version"
                ],
                "properties": {
                  "version": {
                    "type": "string"
                  },
                  "platform": {
                    "type": "string"
                  },
                  "sha1": {
                    "type": "string"
                  },
                  "log_port": {
                    "type": "string",
                    "description": "Port used by the TCP log service."
                  },
                  "service_api_version": {
                    "type": "integer",
                    "enum": [2],
                    "description": "Engine-service API contract revision."
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
)json";

    static const char STATE_OPENAPI[] = R"json(
{
  "/state": {
    "get": {
      "summary": "Observe engine identity, readiness and completed frames",
      "responses": {
        "200": {
          "description": "OK",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "required": [
                  "connection_mode",
                  "engine_instance_id",
                  "ready",
                  "frame"
                ],
                "properties": {
                  "connection_mode": {
                    "type": "boolean",
                    "description": "True when the built-in connection app has initialized and is waiting for a project connection."
                  },
                  "engine_instance_id": {
                    "type": "string",
                    "nullable": true,
                    "description": "Opaque instance token allocated when the engine service attaches in AppInitialize, including on reboot. Null while detached or if startup fails before attachment."
                  },
                  "ready": {
                    "type": "boolean",
                    "description": "Engine and bootstrap collection initialization succeeded for a real project. Does not imply application-specific loading or presentation completed."
                  },
                  "frame": {
                    "type": "integer",
                    "minimum": 0,
                    "maximum": 4294967295,
                    "nullable": true,
                    "description": "Authoritative completed engine frame count sampled before service polling. Zero before the first completed frame; null without an engine. Wraps at 32 bits. Skipped simulation iterations do not advance it."
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
)json";

    static const char OPENAPI_OPENAPI[] = R"json(
{
  "/openapi.json": {
    "get": {
      "summary": "Discover the engine HTTP API",
      "responses": {
        "200": {
          "description": "Includes all currently registered handlers, including native extensions.",
          "content": {
            "application/json": {
              "schema": {
                "type": "object"
              }
            }
          }
        },
        "405": {
          "description": "Method Not Allowed; Allow: GET",
          "content": {
            "application/json": {
              "schema": {
                "type": "object"
              }
            }
          }
        }
      }
    }
  }
}
)json";

    static const char MEMORY_OPENAPI[] = R"json(
{
  "/profiler/memory": {
    "get": {
      "summary": "Read heap allocations and estimated graphics storage",
      "description": "Enable profiler.track_detailed_memory in game.project before startup. Scopes appear on registration. Nested scopes use slash-separated paths and each allocation belongs only to its innermost scope. Native scopes report usable bytes. Lua/Heap reports requested bytes across all engine script contexts, excluding JIT machine code. Lua block counts are approximate because each initial VM state is counted as one allocation. Unscoped includes intercepted allocations outside a scope. A successful realloc retains its original scope and counts as a new allocation. The separate graphics estimate counts each owned allocation once. Its six resource totals also appear under their corresponding Graphics scopes. It can overlap process memory and resource listings.",
      "responses": {
        "200": {
          "description": "One snapshot. Counters are zero when tracking is disabled.",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "required": ["enabled", "scopes", "graphics"],
                "properties": {
                  "enabled": { "type": "boolean", "description": "Native allocation scopes are active." },
                  "graphics": {
                    "type": "object",
                    "description": "Live Metal allocation sizes or WebGPU descriptor estimates. Excludes borrowed swapchain images, temporary transfers and driver overhead. Separate from heap counters and physical residency.",
                    "required": ["enabled", "estimated_bytes", "texture_bytes", "render_target_bytes", "vertex_buffer_bytes", "index_buffer_bytes", "uniform_buffer_bytes", "storage_buffer_bytes"],
                    "properties": {
                      "enabled": { "type": "boolean", "description": "Detailed memory is enabled and the backend supports graphics accounting." },
                      "estimated_bytes": { "type": "integer", "format": "int64", "minimum": 0, "description": "Sum of the six graphics categories." },
                      "texture_bytes": { "type": "integer", "format": "int64", "minimum": 0 },
                      "render_target_bytes": { "type": "integer", "format": "int64", "minimum": 0, "description": "Owned attachments including sampled render targets, MSAA and resolves." },
                      "vertex_buffer_bytes": { "type": "integer", "format": "int64", "minimum": 0 },
                      "index_buffer_bytes": { "type": "integer", "format": "int64", "minimum": 0 },
                      "uniform_buffer_bytes": { "type": "integer", "format": "int64", "minimum": 0 },
                      "storage_buffer_bytes": { "type": "integer", "format": "int64", "minimum": 0 }
                    }
                  },
                  "scopes": {
                    "type": "array",
                    "items": {
                      "type": "object",
                      "required": ["name", "live_bytes", "peak_bytes", "total_bytes", "live_count", "total_count", "graphics_bytes"],
                      "properties": {
                        "name": { "type": "string" },
                        "live_bytes": { "type": "integer", "format": "int64", "minimum": 0 },
                        "peak_bytes": { "type": "integer", "format": "int64", "minimum": 0, "description": "Maximum simultaneous live bytes in this scope." },
                        "total_bytes": { "type": "integer", "format": "int64", "minimum": 0 },
                        "live_count": { "type": "integer", "format": "int64", "minimum": 0 },
                        "total_count": { "type": "integer", "format": "int64", "minimum": 0 },
                        "graphics_bytes": { "type": "integer", "format": "int64", "minimum": 0, "description": "Estimated bytes for this Graphics category. Excluded from live_bytes. All graphics bytes appear under Unscoped without native scope support." }
                      }
                    }
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
)json";

    static const char PROFILE_OPENAPI[] = R"json(
{
  "/": {
    "get": {
      "summary": "Open the engine profiler",
      "responses": {
        "200": {
          "description": "OK",
          "content": {
            "text/html": {
              "schema": {
                "type": "string"
              }
            }
          }
        }
      }
    }
  }
}
)json";

    static const char REDIRECT_OPENAPI[] = R"json(
{
  "/": {
    "get": {
      "summary": "Redirect to the engine service",
      "responses": {
        "302": {
          "description": "Preserves the requested path.",
          "headers": {
            "Location": {
              "schema": {
                "type": "string"
              }
            }
          }
        }
      }
    }
  }
}
)json";

    static const char RESOURCES_OPENAPI[] = R"json(
{
  "/resources_data": {
    "get": {
      "summary": "Get loaded resource statistics",
      "parameters": [
        {
          "name": "timings",
          "in": "query",
          "description": "Set to 1 to include retained initial-load timings from resource.profile=1.",
          "schema": {"type": "integer", "enum": [1]}
        }
      ],
      "responses": {
        "200": {
          "description": "Uses the engine platform byte order. Strings have a uint16 byte length followed by UTF-8 bytes. Starts with the string RESS, followed by records containing name, extension, uint32 memory size, uint32 disk size and uint32 reference count. With ?timings=1, starts with RES2 and each record additionally contains uint32 timing availability (0 or 1), seven uint64 durations in microseconds (total, preload, read, create, post-create, queue, wait), and uint32 PostCreate call count. Timings describe the initial load, include nested callback work, and are unavailable when profiling was disabled or the load is incomplete.",
          "content": {
            "application/octet-stream": {
              "schema": {
                "type": "string",
                "format": "binary"
              }
            }
          }
        },
        "500": {
          "description": "Profiler state is unavailable",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              }
            }
          }
        }
      }
    }
  }
}
)json";

    static const char GAMEOBJECTS_OPENAPI[] = R"json(
{
  "/gameobjects_data": {
    "get": {
      "summary": "Get the game-object hierarchy",
      "responses": {
        "200": {
          "description": "Uses the engine platform byte order. Strings have a uint16 byte length followed by UTF-8 bytes. Starts with the string GOBJ, followed by records containing identifier, resource identifier, type, uint32 index and uint32 parent index.",
          "content": {
            "application/octet-stream": {
              "schema": {
                "type": "string",
                "format": "binary"
              }
            }
          }
        },
        "500": {
          "description": "Profiler state is unavailable",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              }
            }
          }
        }
      }
    }
  }
}
)json";

    static const char SCENE_GRAPH_OPENAPI[] = R"json(
{
  "/scene_graph": {
    "get": {
      "summary": "Get the runtime scene graph",
      "responses": {
        "200": {
          "description": "OK",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "required": [
                  "children"
                ],
                "properties": {
                  "children": {
                    "type": "array",
                    "items": {
                      "$ref": "#/paths/~1scene_graph/get/responses/200/content/application~1json/schema"
                    }
                  }
                },
                "additionalProperties": true,
                "description": "Node properties depend on the component type. Values may be strings, numbers or numeric arrays; boolean properties are encoded as 0 or 1."
              }
            }
          }
        },
        "500": {
          "description": "Profiler state is unavailable",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              }
            }
          }
        }
      }
    }
  }
}
)json";

    static const char POST_OPENAPI[] = R"json(
{
  "/post/{socket}/{message_type}": {
    "post": {
      "summary": "Post an engine message",
      "description": "Encode the payload as protobuf using the registered DDF descriptor. The receiving socket determines which message types it handles. The 1024-byte limit applies except for /post/@resource/reload, which accepts up to 64 MiB.",
      "requestBody": {
        "required": true,
        "content": {
          "application/octet-stream": {
            "schema": {
              "type": "string",
              "format": "binary",
              "maxLength": 1024
            }
          }
        }
      },
      "responses": {
        "200": {
          "description": "The message was decoded and queued. Delivery is asynchronous; this response does not confirm command execution.",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              },
              "example": "OK"
            }
          }
        },
        "400": {
          "description": "Socket lookup, DDF descriptor lookup, body size validation, body reading, protobuf decoding, or message posting failed.",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              }
            }
          }
        }
      },
      "parameters": [
        {
          "name": "socket",
          "in": "path",
          "required": true,
          "schema": {
            "type": "string"
          },
          "example": "@system"
        },
        {
          "name": "message_type",
          "in": "path",
          "required": true,
          "schema": {
            "type": "string"
          },
          "example": "reboot"
        }
      ]
    }
  },
  "/post/@system/reboot": {
    "post": {
      "summary": "Reboot the engine",
      "description": "Optional string fields arg1 through arg6 supply startup arguments.",
      "requestBody": {
        "required": true,
        "content": {
          "application/octet-stream": {
            "schema": {
              "type": "string",
              "format": "binary",
              "maxLength": 1024
            }
          }
        }
      },
      "responses": {
        "200": {
          "description": "The message was decoded and queued. Delivery is asynchronous; this response does not confirm command execution.",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              },
              "example": "OK"
            }
          }
        },
        "400": {
          "description": "Socket lookup, DDF descriptor lookup, body size validation, body reading, protobuf decoding, or message posting failed.",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              }
            }
          }
        }
      },
      "x-defold-protobuf-message": "dmSystemDDF.Reboot",
      "externalDocs": {
        "url": "https://github.com/defold/defold/blob/dev/engine/script/src/script/sys_ddf.proto"
      }
    }
  },
  "/post/@system/exit": {
    "post": {
      "summary": "Exit the engine",
      "description": "Required int32 field code supplies the exit code. Example protobuf bytes for code=0: 08 00.",
      "requestBody": {
        "required": true,
        "content": {
          "application/octet-stream": {
            "schema": {
              "type": "string",
              "format": "binary",
              "maxLength": 1024
            }
          }
        }
      },
      "responses": {
        "200": {
          "description": "The message was decoded and queued. Delivery is asynchronous; this response does not confirm command execution.",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              },
              "example": "OK"
            }
          }
        },
        "400": {
          "description": "Socket lookup, DDF descriptor lookup, body size validation, body reading, protobuf decoding, or message posting failed.",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              }
            }
          }
        }
      },
      "x-defold-protobuf-message": "dmSystemDDF.Exit",
      "externalDocs": {
        "url": "https://github.com/defold/defold/blob/dev/engine/script/src/script/sys_ddf.proto"
      }
    }
  },
  "/post/@system/run_script": {
    "post": {
      "summary": "Run a compiled Lua module",
      "description": "Required field module is a dmLuaDDF.LuaModule.",
      "requestBody": {
        "required": true,
        "content": {
          "application/octet-stream": {
            "schema": {
              "type": "string",
              "format": "binary",
              "maxLength": 1024
            }
          }
        }
      },
      "responses": {
        "200": {
          "description": "The message was decoded and queued. Delivery is asynchronous; this response does not confirm command execution.",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              },
              "example": "OK"
            }
          }
        },
        "400": {
          "description": "Socket lookup, DDF descriptor lookup, body size validation, body reading, protobuf decoding, or message posting failed.",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              }
            }
          }
        }
      },
      "x-defold-protobuf-message": "dmEngineDDF.RunScript",
      "externalDocs": {
        "url": "https://github.com/defold/defold/blob/dev/engine/engine/proto/engine/engine_ddf.proto"
      }
    }
  },
  "/post/@resource/reload": {
    "post": {
      "summary": "Reload engine resources",
      "description": "Repeated string field resources supplies project resource paths, for example /main/main.scriptc. The complete batch is queued together, and all paths lose their cache trust before any reload callbacks run.",
      "requestBody": {
        "required": true,
        "content": {
          "application/octet-stream": {
            "schema": {
              "type": "string",
              "format": "binary",
              "maxLength": 67108864
            }
          }
        }
      },
      "responses": {
        "200": {
          "description": "The message was decoded and queued. Delivery is asynchronous; this response does not confirm command execution.",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              },
              "example": "OK"
            }
          }
        },
        "400": {
          "description": "Socket lookup, DDF descriptor lookup, body size validation, body reading, protobuf decoding, or message posting failed.",
          "content": {
            "text/plain": {
              "schema": {
                "type": "string"
              }
            }
          }
        }
      },
      "x-defold-protobuf-message": "dmResourceDDF.Reload",
      "externalDocs": {
        "url": "https://github.com/defold/defold/blob/dev/engine/resource/proto/resource/resource_ddf.proto"
      }
    }
  }
}
)json";

}

#endif
