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

#ifndef DM_SCREENSHOT_SERVICE_OPENAPI_H
#define DM_SCREENSHOT_SERVICE_OPENAPI_H

namespace dmScreenshot
{
    static const char SCREENSHOT_OPENAPI[] = R"json(
{
  "/screenshot/capabilities": {
    "get": {
      "summary": "Get window capture support, output formats and the current service identity",
      "responses": {
        "200": {
          "description": "Capabilities",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "properties": {
                  "version": {"type": "integer"},
                  "instance_id": {"type": "string"},
                  "supported": {"type": "boolean", "description": "Window readback support. Offscreen targets are checked individually."},
                  "format": {"type": "string", "enum": ["png"]},
                  "formats": {"type": "array", "items": {"type": "string", "enum": ["png", "rgba8"]}},
                  "min_resolution_multiplier": {"type": "number"},
                  "max_resolution_multiplier": {"type": "number"},
                  "max_after_frames": {"type": "integer"}
                },
                "required": ["version", "instance_id", "supported", "format", "formats", "min_resolution_multiplier", "max_resolution_multiplier", "max_after_frames"]
              }
            }
          }
        }
      }
    }
  },
  "/screenshot/capture": {
    "post": {
      "summary": "Capture a screenshot at a relative delay or an exact engine frame",
      "parameters": [
        {
          "name": "X-Screenshot-Instance",
          "in": "header",
          "required": true,
          "schema": {"type": "string"},
          "description": "Engine instance from the capabilities receipt."
        }
      ],
      "requestBody": {
        "required": false,
        "content": {
          "application/json": {
            "schema": {
              "type": "object",
              "additionalProperties": false,
              "not": {"required": ["frame", "after_frames"]},
              "properties": {
                "render_target": {"type": "string", "pattern": "^/.+", "description": "Path of a loaded 2D render target with RGBA8 or BGRA8 COLOR0. Omit for the window. Preserve COLOR0 until capture. Uninitialized or discarded pixels have undefined values even if the capture succeeds."},
                "format": {"type": "string", "enum": ["png", "rgba8"], "default": "png"},
                "resolution_multiplier": {
                  "type": "number",
                  "minimum": 0.01,
                  "maximum": 1.0,
                  "default": 1.0,
                  "description": "Scale both dimensions at capture time. Each rounds to the nearest pixel with a minimum of one. Downscaling uses a Mitchell filter and requires source dimensions of at most 16384 pixels each."
                },
                "frame": {
                  "type": "integer",
                  "minimum": 1,
                  "maximum": 4294967295,
                  "description": "Exact engine frame to capture. Must exceed the completed frame count at acceptance. If rendering skips this frame, the capture fails. Mutually exclusive with after_frames."
                },
                "after_frames": {
                  "type": "integer",
                  "minimum": 0,
                  "maximum": 600,
                  "default": 0,
                  "description": "Rendered frames to skip before capture. Mutually exclusive with frame."
                }
              }
            }
          }
        }
      },
      "responses": {
        "202": {
          "description": "Accepted. Poll status_url until complete or failed.",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "properties": {
                  "instance_id": {"type": "string"},
                  "capture_id": {"type": "integer", "minimum": 1, "maximum": 4294967295},
                  "accepted_frame": {"type": "integer", "minimum": 0, "maximum": 4294967295, "description": "Completed engine frame count when the request was accepted."},
                  "status_url": {"type": "string"},
                  "format": {"type": "string", "enum": ["png", "rgba8"]},
                  "state": {"type": "string", "enum": ["pending", "complete", "failed"]},
                  "width": {"type": "integer"},
                  "height": {"type": "integer"},
                  "file": {
                    "type": "object",
                    "properties": {
                      "url": {"type": "string"},
                      "size": {"type": "integer", "minimum": 1},
                      "sha256": {"type": "string", "pattern": "^[0-9a-f]{64}$"}
                    },
                    "required": ["url", "size", "sha256"]
                  },
                  "error": {"type": "string"}
                },
                "required": ["instance_id", "capture_id", "accepted_frame", "status_url", "state", "format"]
              }
            }
          },
          "headers": {"Location": {"schema": {"type": "string"}}}
        },
        "400": {"description": "Invalid options or missing instance"},
        "404": {"description": "Render target resource is not loaded"},
        "409": {"description": "A screenshot is pending (screenshot_pending) or the requested frame has already finished (frame_passed)."},
        "410": {"description": "Stale instance"},
        "413": {"description": "Request body too large"},
        "415": {"description": "Expected application/json"},
        "500": {"description": "Storage unavailable"},
        "501": {"description": "Readback unsupported"},
        "507": {"description": "Storage full"},
        "default": {
          "description": "Error with a machine-readable code and a message.",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "properties": {
                  "error": {
                    "type": "object",
                    "properties": {"code": {"type": "string"}, "message": {"type": "string"}},
                    "required": ["code", "message"]
                  }
                },
                "required": ["error"]
              }
            }
          }
        }
      }
    }
  },
  "/screenshot/status/{id}": {
    "get": {
      "summary": "Read the receipt for this capture",
      "parameters": [
        {"name": "id", "in": "path", "required": true, "schema": {"type": "integer", "minimum": 1, "maximum": 4294967295}},
        {
          "name": "X-Screenshot-Instance",
          "in": "header",
          "required": false,
          "schema": {"type": "string"},
          "description": "Engine instance from the capabilities receipt."
        }
      ],
      "responses": {
        "200": {
          "description": "Dimensions and file details are present on completion. A failed capture has an error.",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "properties": {
                  "instance_id": {"type": "string"},
                  "capture_id": {"type": "integer", "minimum": 1, "maximum": 4294967295},
                  "accepted_frame": {"type": "integer", "minimum": 0, "maximum": 4294967295, "description": "Completed engine frame count when the request was accepted."},
                  "engine_frame": {"type": "integer", "minimum": 0, "maximum": 4294967295, "description": "Frame at readback. Before readback, failures report the requested exact frame or the completed frame count for a relative delay. Wraps at 32 bits."},
                  "status_url": {"type": "string"},
                  "format": {"type": "string", "enum": ["png", "rgba8"]},
                  "state": {"type": "string", "enum": ["pending", "complete", "failed"]},
                  "width": {"type": "integer"},
                  "height": {"type": "integer"},
                  "file": {
                    "type": "object",
                    "properties": {
                      "url": {"type": "string"},
                      "size": {"type": "integer", "minimum": 1},
                      "sha256": {"type": "string", "pattern": "^[0-9a-f]{64}$"}
                    },
                    "required": ["url", "size", "sha256"]
                  },
                  "error": {"type": "string"}
                },
                "required": ["instance_id", "capture_id", "accepted_frame", "status_url", "state", "format"]
              }
            }
          }
        },
        "410": {"description": "Stale capture or instance"},
        "default": {
          "description": "Error with a machine-readable code and a message.",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "properties": {
                  "error": {
                    "type": "object",
                    "properties": {"code": {"type": "string"}, "message": {"type": "string"}},
                    "required": ["code", "message"]
                  }
                },
                "required": ["error"]
              }
            }
          }
        }
      }
    }
  },
  "/screenshot/files/{id}": {
    "get": {
      "summary": "Download a completed screenshot",
      "parameters": [
        {"name": "id", "in": "path", "required": true, "schema": {"type": "integer", "minimum": 1, "maximum": 4294967295}},
        {
          "name": "X-Screenshot-Instance",
          "in": "header",
          "required": false,
          "schema": {"type": "string"},
          "description": "Engine instance from the capabilities receipt."
        }
      ],
      "responses": {
        "200": {
          "description": "PNG image or tightly packed RGBA8 bytes in top-to-bottom row order. Dimensions are in the status receipt.",
          "content": {
            "image/png": {"schema": {"type": "string", "format": "binary"}},
            "application/octet-stream": {"schema": {"type": "string", "format": "binary"}}
          }
        },
        "409": {"description": "Pending or failed capture"},
        "410": {"description": "Stale capture or instance"},
        "default": {
          "description": "Error with a machine-readable code and a message.",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "properties": {
                  "error": {
                    "type": "object",
                    "properties": {"code": {"type": "string"}, "message": {"type": "string"}},
                    "required": ["code", "message"]
                  }
                },
                "required": ["error"]
              }
            }
          }
        }
      }
    },
    "delete": {
      "summary": "Cancel a capture before readback or delete a finished capture and its data",
      "parameters": [
        {"name": "id", "in": "path", "required": true, "schema": {"type": "integer", "minimum": 1, "maximum": 4294967295}},
        {
          "name": "X-Screenshot-Instance",
          "in": "header",
          "required": true,
          "schema": {"type": "string"},
          "description": "Engine instance from the capabilities receipt."
        }
      ],
      "responses": {
        "204": {"description": "Capture canceled or deleted"},
        "400": {"description": "Missing instance"},
        "409": {"description": "Readback has started and the capture is still pending"},
        "410": {"description": "Stale capture or instance"},
        "default": {
          "description": "Error with a machine-readable code and a message.",
          "content": {
            "application/json": {
              "schema": {
                "type": "object",
                "properties": {
                  "error": {
                    "type": "object",
                    "properties": {"code": {"type": "string"}, "message": {"type": "string"}},
                    "required": ["code", "message"]
                  }
                },
                "required": ["error"]
              }
            }
          }
        }
      }
    }
  }
}
)json";
}

#endif
