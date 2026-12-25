# GraphQL client <!-- help:notitle -->

**GraphQL client**

Works with GraphQL endpoints and tests them.

Requests are written in the editor, in files that end in *.graphql* or *.gql*.
The client sends the operation under the cursor, shows the response and its
errors, and receives the events of subscriptions.

*bluerig -L <directory>* opens the first *.graphql* or *.gql* file of the
directory or of its subdirectories one level down. When there is none, the
editor opens a new file, *queries.graphql*.
The menus HTTP, Drawing, Format and Plugins are hidden in this mode.

**Editor**

|  |  |
|--|--|
| F5 | Send the query or mutation; pressed again, cancel it |
| F5 on a subscription | Open or close this subscription |
| Shift-F5 | Show the response in a window of its own; pressed again, change its view |
| Ctrl-Space | Complete a field, an argument, a value, a fragment or a variable |
| Ctrl-Enter, Alt-. | Go to the definition of the fragment or variable |
| Alt-g | Find all the uses of the fragment or variable |
| {{key:FilePrev|Alt-Minus}}, {{key:FileNext|Alt-Plus}} | Go back or forward in the history of jumps |
| Alt-P | Format the operations and fragments of the file |

**Collections**

|  |  |
|--|--|
| Enter, F4 | Open the file at the definition of the operation or fragment |
| F3, Ins | Add a query at the end of the file |
| F6 | The environment of the HTTP client the values of *{{name}}* come from |
| F7 | Create a *.graphql* file with the address of a server and a first query |
| F8, Del | Delete the definition with its blocks of code |

**Variables**

|  |  |
|--|--|
| F5 | Send the operation with these values |
| Ctrl-Space | Offer names of variables, fields of objects and values of enums |
| Ctrl-Space inside quotes | Offer values from the server |

**Schema**

|  |  |
|--|--|
| Enter | Insert a field or a group of fields, or go to a type |
| Space | Mark or unmark the field |
| Right, Left | Open or close the row. A field has its arguments and its type |
| F2 | Create a fragment for the type |
| F3 | Create an operation from the field or type |
| F4 | Show the definition of the type in SDL in a window at the bottom |
| F5 | Load the schema again |
| F7 | Find a type or a field by its name |

**Errors**

|  |  |
|--|--|
| Enter | Go to the place of the error in the file |

**Events**

|  |  |
|--|--|
| F4 | Open the events in the editor, one JSON object a line |
| F5 | Close all the connections |
| F8 | Clear the window |

**GraphQL menu**

| Command | Action |
|--|--|
| Run operation | Send the operation under the cursor |
| Format | Format the operations and fragments of the file |
| Values to variables | Replace the values in the operation with variables |
| Rename... | Rename the fragment, variable or operation under the cursor |
| Copy as cURL | Copy the operation as a curl command |
| Response view | Show the response in a window of its own; again, change its view |
| Save response... | Save the body of the response to a file |
| History | Open the history of requests |
| Update schema... | Load the schema from the server or from a file |
| Environment... | The environment of the HTTP client the values of *{{name}}* come from |
| Trust hooks... | Look at *http-hooks.lua* and decide whether to trust it |
| New collection... | Create a *.graphql* file with the address of a server and a first query |

*Format* leaves comments, *# @...* blocks and operations with errors as they
are.

*Values to variables* takes the types of the variables from the schema and
writes the values to the *.var* file. When a part of the text is selected, the
command replaces only the values in the selection.

*Rename...* renames a fragment in all the files of the project: the git
repository or, without one, the directory of the file. When one of these files
is open and not saved, nothing changes. Renaming a variable or an operation
changes its entry in the *.var* file too.

**First query**

The line *# @endpoint* sets the address of the server. In this example the query
*Check* returns the name of the root query type.

```
# @endpoint https://api.example.com/graphql

query Check {
  __typename
}
```

Sending (F5) runs the query under the cursor, and the response appears in the
Body window. The file does not have to be saved before that.

Collections, Variables and the windows of the response open together with the
file. Collections, Variables and Schema can be closed and opened again in the
Window menu.

In the Collections window a letter stands before the name:

|  |  |
|--|--|
|  | *Q* - query |
|  | *M* - mutation |
|  | *S* - subscription |
|  | *F* - fragment |

**File of queries**

The address of the server and the common settings of the file stand before the
first operation or fragment. For GraphQL these lines are comments.

```
# @endpoint {{base}}/graphql
# @header Authorization: Bearer {{token}}

query Orders($first: Int = 10) {
  orders(first: $first) { id total }
}
```

The client takes *base* and *token* from the chosen environment.
By default *Orders* asks for ten orders.

| Line | Purpose |
|--|--|
| # *@endpoint* URL | The address of the server |
| # *@header* Name: value | A header for all the requests of the file |
| # *@subscriptions* URL | A separate address for subscriptions |
| # *@env* NAME | The environment when no other is chosen |
| # *@timeout* N | How long to wait for the response, in seconds |
| # *@no-redirect* | Do not follow redirects |
| # *@no-cookie-jar* | Do not use the cookies of the session |

The blocks *@pre* and *@post* belong to one operation and stand after it.
There is an example in the section "Scripts and hooks".

**Sending**

The client sends the current text of the editor, with the changes that are not
saved.

When one operation is selected, the client sends it. Without a selection it
takes the operation under the cursor, also when the cursor is in its block of
code. At the start of the file or between operations, sending works only when
the file has one operation.

The client adds all the fragments the operation needs. It looks for them in the
current file and in the *.graphql* and *.gql* files of the same directory and of
its subdirectories one level down. Nothing is sent when a needed fragment is
missing or when these files have two fragments with the same name.

**Responses and errors**

The Body window shows the formatted body of the response, Headers shows the
headers. Changing the view (Shift-F5) opens the Response window at the right
with the whole response. The views go round: raw, headers only, formatted.

The bottom frame of the Body window has the result, the HTTP status, the time
and the size of the response.

| Result | Meaning |
|--|--|
| OK | The request succeeded |
| FAIL | HTTP status 400 or higher |
| ERRORS | The response has GraphQL errors |

A response can have GraphQL errors even with HTTP status 200. The Errors window
shows the place of each error in the file and its message.
When there are errors, the check *GraphQL errors* on the Tests tab fails.

*History* in the GraphQL menu shows the time of sending, the result, the name of
the operation and the values of its variables. Choosing a row (Enter) goes back
to the operation with the values it was sent with.

**Values of variables**

The Variables window shows the variables of the operation under the cursor as a
JSON object. For required variables that the object does not have yet, the
client adds empty values.

For the operation *Orders* the value of *first* in the Variables window replaces
the default value. Here five orders are requested instead of ten.

```
{ "first": 5 }
```

The list of values from the server (Ctrl-Space inside quotes) shows a code and a
name, for example *EU Europe*, and searches by their first letters. The client
takes the values from the responses it has received. When there are none yet,
*Ask the server* requests them. Changing the environment clears the list.

The values of all the operations are kept beside the file of queries. For
*shop.graphql* the client creates the file *shop.graphql.var*. Its keys are the
names of the operations:

```
{
  "Orders": { "first": 5 }
}
```

The client saves the values on editing and on sending. When the text of the
Variables window is not a JSON object, the client does not save the changes and
does not send the request. *{{secret:NAME}}* can stand in place of a value. The
client takes the secret from the file *secrets.env* of the same directory.

**Schema of the server**

*Update schema...* in the GraphQL menu loads the schema from the address
*# @endpoint* with the headers and the environment of the file. When there is no
schema yet, the Schema window offers to load it.

The button *From file...* loads the result of an introspection from a JSON file.
When a new schema cannot be loaded, the old one stays. The schemas are kept in
*~/.cache/bluerig/graphql/*, one for each combination of address, environment
and token.

**Schema window**

The root types are at the top, then the other types by groups and the
directives. Deprecated fields are gray. As the cursor moves in a query, the
Schema window goes to the type of the current selection.

Choosing a row (Enter) depends on what is in it:

| Row | What is inserted or opened |
|--|--|
| Field | This field, into the query |
| Type | The fields of this type that need no nested selection |
| Argument or the row of the returned type | That type in the tree |

Creating a fragment (F2) adds a fragment for the type at the end of the file and
inserts its spread at the cursor.

Creating an operation (F3) from a field of a root type, Query or Mutation, makes
all its arguments variables. For another type it creates a query that returns
this type.

Marking fields (Space) limits the insertion, the fragment and the operation to
the marked fields.

**Completion of queries**

The language server *gqlls* checks the queries and offers completions from the
schema.

Inside a selection the first item of the list, *all fields of ...*, adds the
missing fields that need no nested selection.

**Subscriptions**

Sending a *subscription* operation (F5) opens a WebSocket connection and the
Events window. Sending the same operation again closes only this subscription.

Several subscriptions can be open at once, and queries and mutations can be sent
meanwhile. The Events window keeps the last 500 events of all the subscriptions.
New events appear at the bottom.

Closing the Events window closes all the subscriptions.

The bottom frame has the state, the name of the subscription, the number of
events and the time of the connection. With several subscriptions it has their
number and the number of events of each.

| State | Meaning |
|--|--|
| CONNECTING | The connection is being made |
| LIVE | The client receives events |
| COMPLETED | The server has completed the subscription |
| CLOSED | The user has closed the connection |
| ERROR | The connection could not be made or was lost. The reason is in the window |

**Connection of subscriptions**

Subscriptions need libcurl 8.11 or later. The client uses the protocol
*graphql-transport-ws*. When the address *# @subscriptions* is not set, the
client takes *# @endpoint* and replaces *https* with *wss* and *http* with *ws*.

The *# @header* headers are sent when the connection is made and in the message
*connection_init*. The block *@post* does not run for subscriptions.

**Scripts and hooks**

A block of Lua code stands right after the operation. Each line of the block
starts with *#*.

| Block | When it runs |
|--|--|
| # *@pre* {% ... # %} | Before the operation is sent |
| # *@post* {% ... # %} | After the response is received |

Before the first run the client asks whether to trust this code. After a change
of the code it asks again. Without trust nothing is sent.

In this example the script adds the parameter *debug=1* to the address of the
request. The client sends the fragment *OrderFields* together with the query
*Orders*.

```
# @endpoint {{base}}/graphql
# @header Authorization: Bearer {{token}}

query Orders($first: Int = 10) {
  orders(first: $first) { ...OrderFields }
}
# @pre {%
# req.url = req.url .. '?debug=1'
# %}

fragment OrderFields on Order { id total }
```

The environments, the secrets, the scripts and the hooks are the same as those
of the [REST client](rest.md#rest-client).
